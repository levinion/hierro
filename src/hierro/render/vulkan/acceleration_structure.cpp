#include "hierro/native/vulkan.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/gpu_context.hpp"
#include "hierro/render/vulkan/renderer_internal.hpp"
#include "hierro/render/vertex.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace hierro {

struct AccelerationStructure::Impl {
  GpuContext* gpu = nullptr;
  vk::AccelerationStructureTypeKHR type = vk::AccelerationStructureTypeKHR::eBottomLevel;
  std::unique_ptr<BufferInternal> storage;
  vk::raii::AccelerationStructureKHR structure = nullptr;
  GpuAddress address = 0;
};

struct AccelerationStructureInternal {
  static std::unique_ptr<AccelerationStructure>
  create(std::unique_ptr<AccelerationStructure::Impl> impl) {
    std::unique_ptr<AccelerationStructure> result(new AccelerationStructure());
    result->impl_ = std::move(impl);
    return result;
  }

  static AccelerationStructure::Impl& get(AccelerationStructure& value) {
    return *value.impl_;
  }

  static const AccelerationStructure::Impl& get(const AccelerationStructure& value) {
    return *value.impl_;
  }
};

AccelerationStructure::AccelerationStructure() = default;

AccelerationStructure::~AccelerationStructure() = default;

AccelerationStructure::AccelerationStructure(AccelerationStructure&&) noexcept = default;

AccelerationStructure& AccelerationStructure::operator=(AccelerationStructure&&) noexcept = default;

AccelerationStructure::AccelerationStructure(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

GpuAddress AccelerationStructure::address() const {
  return this->impl_->address;
}

bool AccelerationStructure::is_top_level() const {
  return this->impl_->type == vk::AccelerationStructureTypeKHR::eTopLevel;
}

namespace {
  hierro::StatusOr<std::unique_ptr<AccelerationStructure>> build(
    GpuContext& gpu,
    vk::AccelerationStructureTypeKHR type,
    const vk::AccelerationStructureGeometryKHR& geometry,
    uint32_t primitive_count
  ) {
    if (primitive_count == 0) {
      return hierro::InvalidArgument("acceleration-structure build requires primitives");
    }
    auto impl = std::make_unique<AccelerationStructure::Impl>();
    impl->gpu = &gpu;
    impl->type = type;
    auto result = AccelerationStructureInternal::create(std::move(impl));
    auto& state = AccelerationStructureInternal::get(*result);

    auto build_info = vk::AccelerationStructureBuildGeometryInfoKHR()
                        .setType(type)
                        .setFlags(vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace)
                        .setMode(vk::BuildAccelerationStructureModeKHR::eBuild)
                        .setGeometryCount(1)
                        .setPGeometries(&geometry);
    const std::array primitive_counts { primitive_count };
    auto sizes = gpu.device->device.getAccelerationStructureBuildSizesKHR(
      vk::AccelerationStructureBuildTypeKHR::eDevice,
      build_info,
      primitive_counts
    );
    if (sizes.accelerationStructureSize == 0 || sizes.buildScratchSize == 0) {
      return hierro::DeviceError("driver returned empty acceleration-structure build sizes");
    }

    HIERRO_ASSIGN_OR_RETURN(
      state.storage,
      BufferInternal::init_device_local(
        gpu,
        vk::BufferCreateInfo()
          .setSize(sizes.accelerationStructureSize)
          .setUsage(
            vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR
            | vk::BufferUsageFlagBits::eShaderDeviceAddress
          )
      )
    );
    auto as_create_info = vk::AccelerationStructureCreateInfoKHR()
                            .setBuffer(state.storage->buffer)
                            .setOffset(0)
                            .setSize(sizes.accelerationStructureSize)
                            .setType(type);
    VK_ASSIGN_OR_RETURN(
      state.structure,
      gpu.device->device.createAccelerationStructureKHR(as_create_info)
    );

    auto properties = gpu.device->physical_device.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceAccelerationStructurePropertiesKHR>();
    const auto alignment = std::max<vk::DeviceSize>(
      1,
      properties.get<vk::PhysicalDeviceAccelerationStructurePropertiesKHR>()
        .minAccelerationStructureScratchOffsetAlignment
    );
    if (sizes.buildScratchSize > std::numeric_limits<vk::DeviceSize>::max() - alignment + 1) {
      return hierro::ResourceExhausted("acceleration-structure scratch buffer size overflow");
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto scratch,
      BufferInternal::init_device_local(
        gpu,
        vk::BufferCreateInfo()
          .setSize(sizes.buildScratchSize + alignment - 1)
          .setUsage(
            vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
          )
      )
    );
    auto scratch_address = scratch->get_address();
    if (scratch_address > std::numeric_limits<GpuAddress>::max() - alignment + 1) {
      return hierro::ResourceExhausted("acceleration-structure scratch address overflow");
    }
    scratch_address = (scratch_address + alignment - 1) & ~(GpuAddress(alignment) - 1);

    build_info.setDstAccelerationStructure(*state.structure)
      .setScratchData(vk::DeviceOrHostAddressKHR().setDeviceAddress(scratch_address));
    const auto build_range = vk::AccelerationStructureBuildRangeInfoKHR()
                               .setPrimitiveCount(primitive_count)
                               .setPrimitiveOffset(0)
                               .setFirstVertex(0)
                               .setTransformOffset(0);
    const std::array build_infos { build_info };
    const std::array build_ranges { &build_range };
    HIERRO_RETURN_IF_ERROR(
      gpu.submit_immediate([&](vk::raii::CommandBuffer& command_buffer) -> hierro::Status {
        command_buffer.buildAccelerationStructuresKHR(build_infos, build_ranges);
        const auto barrier =
          vk::MemoryBarrier2()
            .setSrcStageMask(vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR)
            .setSrcAccessMask(vk::AccessFlagBits2::eAccelerationStructureWriteKHR)
            .setDstStageMask(
              vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR
              | vk::PipelineStageFlagBits2::eAllGraphics
              | vk::PipelineStageFlagBits2::eComputeShader
            )
            .setDstAccessMask(vk::AccessFlagBits2::eAccelerationStructureReadKHR);
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(barrier));
        return hierro::Ok();
      })
    );

    auto address_info =
      vk::AccelerationStructureDeviceAddressInfoKHR().setAccelerationStructure(*state.structure);
    state.address = gpu.device->device.getAccelerationStructureAddressKHR(address_info);
    if (state.address == 0) {
      return hierro::DeviceError("driver returned a null acceleration-structure address");
    }
    return result;
  }
} // namespace

hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
AccelerationStructure::build_bottom_level(Renderer& renderer, const Geometry& geometry) {
  auto& gpu = RendererInternal::gpu(renderer);
  if (!gpu.device->ray_query_enabled) {
    return hierro::Unsupported("hardware ray query is not enabled on this device");
  }
  auto& geometry_impl = GeometryInternal::get(geometry);
  if (
    !geometry_impl.vertex_buffer || !geometry_impl.index_buffer || geometry_impl.index_count < 3
  ) {
    return hierro::InvalidArgument("BLAS requires non-empty vertex and index buffers");
  }
  if (geometry_impl.vertex_buffer->gpu_ != &gpu || geometry_impl.index_buffer->gpu_ != &gpu) {
    return hierro::InvalidArgument("BLAS geometry belongs to a different GPU context");
  }
  if (geometry_impl.index_count % 3 != 0) {
    return hierro::InvalidArgument("BLAS index count must be a multiple of three");
  }
  if (geometry_impl.vertex_buffer->size() % sizeof(Vertex) != 0) {
    return hierro::InvalidArgument("BLAS vertex buffer does not contain packed Hierro vertices");
  }
  const auto vertex_count = geometry_impl.vertex_buffer->size() / sizeof(Vertex);
  if (vertex_count == 0 || vertex_count > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("BLAS vertex count is out of range");
  }
  if (
    geometry_impl.index_buffer->size()
    < vk::DeviceSize(geometry_impl.index_count) * sizeof(uint32_t)
  ) {
    return hierro::InvalidArgument("BLAS index count exceeds its index buffer");
  }

  auto triangles = vk::AccelerationStructureGeometryTrianglesDataKHR()
                     .setVertexFormat(vk::Format::eR32G32B32Sfloat)
                     .setVertexData(
                       vk::DeviceOrHostAddressConstKHR().setDeviceAddress(
                         geometry_impl.vertex_buffer->get_address()
                       )
                     )
                     .setVertexStride(sizeof(Vertex))
                     .setMaxVertex(static_cast<uint32_t>(vertex_count - 1))
                     .setIndexType(vk::IndexType::eUint32)
                     .setIndexData(
                       vk::DeviceOrHostAddressConstKHR().setDeviceAddress(
                         geometry_impl.index_buffer->get_address()
                       )
                     );
  auto as_geometry = vk::AccelerationStructureGeometryKHR()
                       .setGeometryType(vk::GeometryTypeKHR::eTriangles)
                       .setGeometry(vk::AccelerationStructureGeometryDataKHR(triangles))
                       .setFlags(vk::GeometryFlagBitsKHR::eOpaque);
  return build(
    gpu,
    vk::AccelerationStructureTypeKHR::eBottomLevel,
    as_geometry,
    geometry_impl.index_count / 3
  );
}

namespace {
  vk::TransformMatrixKHR to_vulkan_transform(const glm::mat4& matrix) {
    // glm is column-major; Vulkan expects the top three rows of the 3x4 matrix.
    return vk::TransformMatrixKHR(
      { std::array<float, 4> { matrix[0][0], matrix[1][0], matrix[2][0], matrix[3][0] },
        std::array<float, 4> { matrix[0][1], matrix[1][1], matrix[2][1], matrix[3][1] },
        std::array<float, 4> { matrix[0][2], matrix[1][2], matrix[2][2], matrix[3][2] } }
    );
  }
} // namespace

hierro::StatusOr<std::unique_ptr<AccelerationStructure>> AccelerationStructure::build_top_level(
  Renderer& renderer,
  std::span<const RayTracingInstance> instances
) {
  auto& gpu = RendererInternal::gpu(renderer);
  if (!gpu.device->ray_query_enabled) {
    return hierro::Unsupported("hardware ray query is not enabled on this device");
  }
  if (instances.empty()) {
    return hierro::InvalidArgument("TLAS requires at least one BLAS instance");
  }
  if (instances.size() > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("TLAS instance count exceeds uint32_t");
  }

  std::vector<vk::AccelerationStructureInstanceKHR> gpu_instances;
  gpu_instances.reserve(instances.size());
  for (const auto& instance : instances) {
    if (!instance.bottom_level || instance.bottom_level->is_top_level()) {
      return hierro::InvalidArgument("TLAS instances must reference a built BLAS");
    }
    if (AccelerationStructureInternal::get(*instance.bottom_level).gpu != &gpu) {
      return hierro::InvalidArgument("TLAS BLAS belongs to a different GPU context");
    }
    if (instance.custom_index > 0x00ffffff) {
      return hierro::InvalidArgument("TLAS custom index exceeds its 24-bit field");
    }
    gpu_instances.emplace_back(
      to_vulkan_transform(instance.transform),
      instance.custom_index,
      instance.mask,
      0,
      vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable,
      instance.bottom_level->address()
    );
  }

  const vk::DeviceSize instance_bytes =
    sizeof(vk::AccelerationStructureInstanceKHR) * gpu_instances.size();
  HIERRO_ASSIGN_OR_RETURN(
    auto instance_buffer,
    BufferInternal::init(
      gpu,
      vk::BufferCreateInfo()
        .setSize(instance_bytes)
        .setUsage(
          vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
    )
  );
  HIERRO_RETURN_IF_ERROR(instance_buffer->write(gpu_instances.data(), instance_bytes));

  auto instances_data =
    vk::AccelerationStructureGeometryInstancesDataKHR().setArrayOfPointers(vk::False).setData(
      vk::DeviceOrHostAddressConstKHR().setDeviceAddress(instance_buffer->get_address())
    );
  auto as_geometry = vk::AccelerationStructureGeometryKHR()
                       .setGeometryType(vk::GeometryTypeKHR::eInstances)
                       .setGeometry(vk::AccelerationStructureGeometryDataKHR(instances_data));
  return build(
    gpu,
    vk::AccelerationStructureTypeKHR::eTopLevel,
    as_geometry,
    static_cast<uint32_t>(gpu_instances.size())
  );
}

namespace native::vulkan {
  vk::AccelerationStructureKHR
  acceleration_structure_handle(const AccelerationStructure& acceleration_structure) {
    return *AccelerationStructureInternal::get(acceleration_structure).structure;
  }
} // namespace native::vulkan

} // namespace hierro
