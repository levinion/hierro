#include "hierro/renderer/acceleration_structure.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace hierro {

hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
AccelerationStructure::build_bottom_level(Renderer& renderer, const Geometry& geometry) {
  if (!renderer.device->ray_query_enabled) {
    return hierro::Unsupported("hardware ray query is not enabled on this device");
  }
  if (!geometry.vertex_buffer || !geometry.index_buffer || geometry.index_count < 3) {
    return hierro::InvalidArgument("BLAS requires non-empty vertex and index buffers");
  }
  if (
    geometry.vertex_buffer->renderer_ != &renderer || geometry.index_buffer->renderer_ != &renderer
  ) {
    return hierro::InvalidArgument("BLAS geometry belongs to a different Renderer");
  }
  if (geometry.index_count % 3 != 0) {
    return hierro::InvalidArgument("BLAS index count must be a multiple of three");
  }
  if (geometry.vertex_buffer->size() % sizeof(Vertex) != 0) {
    return hierro::InvalidArgument("BLAS vertex buffer does not contain packed Hierro vertices");
  }
  const auto vertex_count = geometry.vertex_buffer->size() / sizeof(Vertex);
  if (vertex_count == 0 || vertex_count > std::numeric_limits<uint32_t>::max()) {
    return hierro::ResourceExhausted("BLAS vertex count is out of range");
  }
  if (geometry.index_buffer->size() < vk::DeviceSize(geometry.index_count) * sizeof(uint32_t)) {
    return hierro::InvalidArgument("BLAS index count exceeds its index buffer");
  }

  auto triangles =
    vk::AccelerationStructureGeometryTrianglesDataKHR()
      .setVertexFormat(vk::Format::eR32G32B32Sfloat)
      .setVertexData(
        vk::DeviceOrHostAddressConstKHR().setDeviceAddress(geometry.vertex_buffer->get_address())
      )
      .setVertexStride(sizeof(Vertex))
      .setMaxVertex(static_cast<uint32_t>(vertex_count - 1))
      .setIndexType(vk::IndexType::eUint32)
      .setIndexData(
        vk::DeviceOrHostAddressConstKHR().setDeviceAddress(geometry.index_buffer->get_address())
      );
  auto as_geometry = vk::AccelerationStructureGeometryKHR()
                       .setGeometryType(vk::GeometryTypeKHR::eTriangles)
                       .setGeometry(vk::AccelerationStructureGeometryDataKHR(triangles))
                       .setFlags(vk::GeometryFlagBitsKHR::eOpaque);
  return build(
    renderer,
    vk::AccelerationStructureTypeKHR::eBottomLevel,
    as_geometry,
    geometry.index_count / 3
  );
}

hierro::StatusOr<std::unique_ptr<AccelerationStructure>> AccelerationStructure::build_top_level(
  Renderer& renderer,
  std::span<const RayTracingInstance> instances
) {
  if (!renderer.device->ray_query_enabled) {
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
    if (instance.bottom_level->renderer_ != &renderer) {
      return hierro::InvalidArgument("TLAS BLAS belongs to a different Renderer");
    }
    if (instance.custom_index > 0x00ffffff) {
      return hierro::InvalidArgument("TLAS custom index exceeds its 24-bit field");
    }
    gpu_instances.emplace_back(
      instance.transform,
      instance.custom_index,
      instance.mask,
      0,
      instance.flags,
      instance.bottom_level->address()
    );
  }

  const vk::DeviceSize instance_bytes =
    sizeof(vk::AccelerationStructureInstanceKHR) * gpu_instances.size();
  ASSIGN_OR_RETURN(
    auto instance_buffer,
    Buffer::init(
      renderer,
      vk::BufferCreateInfo()
        .setSize(instance_bytes)
        .setUsage(
          vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
    )
  );
  RETURN_IF_ERROR(instance_buffer->write(gpu_instances.data(), instance_bytes));

  auto instances_data =
    vk::AccelerationStructureGeometryInstancesDataKHR().setArrayOfPointers(vk::False).setData(
      vk::DeviceOrHostAddressConstKHR().setDeviceAddress(instance_buffer->get_address())
    );
  auto as_geometry = vk::AccelerationStructureGeometryKHR()
                       .setGeometryType(vk::GeometryTypeKHR::eInstances)
                       .setGeometry(vk::AccelerationStructureGeometryDataKHR(instances_data));
  return build(
    renderer,
    vk::AccelerationStructureTypeKHR::eTopLevel,
    as_geometry,
    static_cast<uint32_t>(gpu_instances.size())
  );
}

hierro::StatusOr<std::unique_ptr<AccelerationStructure>> AccelerationStructure::build(
  Renderer& renderer,
  vk::AccelerationStructureTypeKHR type,
  const vk::AccelerationStructureGeometryKHR& geometry,
  uint32_t primitive_count
) {
  if (primitive_count == 0) {
    return hierro::InvalidArgument("acceleration-structure build requires primitives");
  }

  auto result = std::make_unique<AccelerationStructure>();
  result->renderer_ = &renderer;
  result->type_ = type;

  auto build_info = vk::AccelerationStructureBuildGeometryInfoKHR()
                      .setType(type)
                      .setFlags(vk::BuildAccelerationStructureFlagBitsKHR::ePreferFastTrace)
                      .setMode(vk::BuildAccelerationStructureModeKHR::eBuild)
                      .setGeometryCount(1)
                      .setPGeometries(&geometry);
  const std::array primitive_counts { primitive_count };
  auto sizes = renderer.device->device.getAccelerationStructureBuildSizesKHR(
    vk::AccelerationStructureBuildTypeKHR::eDevice,
    build_info,
    primitive_counts
  );
  if (sizes.accelerationStructureSize == 0 || sizes.buildScratchSize == 0) {
    return hierro::DeviceError("driver returned empty acceleration-structure build sizes");
  }

  ASSIGN_OR_RETURN(
    result->storage_,
    Buffer::init_device_local(
      renderer,
      vk::BufferCreateInfo()
        .setSize(sizes.accelerationStructureSize)
        .setUsage(
          vk::BufferUsageFlagBits::eAccelerationStructureStorageKHR
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
        )
    )
  );
  auto as_create_info = vk::AccelerationStructureCreateInfoKHR()
                          .setBuffer(result->storage_->buffer)
                          .setOffset(0)
                          .setSize(sizes.accelerationStructureSize)
                          .setType(type);
  VK_ASSIGN_OR_RETURN(
    result->structure_,
    renderer.device->device.createAccelerationStructureKHR(as_create_info)
  );

  auto properties = renderer.device->physical_device.getProperties2<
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
  ASSIGN_OR_RETURN(
    auto scratch,
    Buffer::init_device_local(
      renderer,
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

  build_info.setDstAccelerationStructure(*result->structure_)
    .setScratchData(vk::DeviceOrHostAddressKHR().setDeviceAddress(scratch_address));
  const auto build_range = vk::AccelerationStructureBuildRangeInfoKHR()
                             .setPrimitiveCount(primitive_count)
                             .setPrimitiveOffset(0)
                             .setFirstVertex(0)
                             .setTransformOffset(0);
  const std::array build_infos { build_info };
  const std::array build_ranges { &build_range };
  ASSIGN_OR_RETURN(auto command_buffer, renderer.begin_single_time_commands());
  command_buffer.buildAccelerationStructuresKHR(build_infos, build_ranges);
  const auto acceleration_structure_barrier =
    vk::MemoryBarrier2()
      .setSrcStageMask(vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR)
      .setSrcAccessMask(vk::AccessFlagBits2::eAccelerationStructureWriteKHR)
      .setDstStageMask(
        vk::PipelineStageFlagBits2::eAccelerationStructureBuildKHR
        | vk::PipelineStageFlagBits2::eAllGraphics | vk::PipelineStageFlagBits2::eComputeShader
      )
      .setDstAccessMask(vk::AccessFlagBits2::eAccelerationStructureReadKHR);
  command_buffer.pipelineBarrier2(
    vk::DependencyInfo().setMemoryBarriers(acceleration_structure_barrier)
  );
  RETURN_IF_ERROR(renderer.end_single_time_commands(std::move(command_buffer)));

  auto address_info =
    vk::AccelerationStructureDeviceAddressInfoKHR().setAccelerationStructure(*result->structure_);
  result->address_ = renderer.device->device.getAccelerationStructureAddressKHR(address_info);
  if (result->address_ == 0) {
    return hierro::DeviceError("driver returned a null acceleration-structure address");
  }
  return result;
}

} // namespace hierro
