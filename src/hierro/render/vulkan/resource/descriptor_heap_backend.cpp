#include "descriptor_backend_internal.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/rhi/acceleration_structure.hpp"
#include <array>
#include <limits>
#include <vector>

namespace hierro {
namespace {
  bool checked_add(vk::DeviceSize a, vk::DeviceSize b, vk::DeviceSize& out) {
    if (a > std::numeric_limits<vk::DeviceSize>::max() - b) {
      return false;
    }
    out = a + b;
    return true;
  }

  bool checked_mul(vk::DeviceSize a, vk::DeviceSize b, vk::DeviceSize& out) {
    if (b != 0 && a > std::numeric_limits<vk::DeviceSize>::max() / b) {
      return false;
    }
    out = a * b;
    return true;
  }

  hierro::StatusOr<vk::DeviceSize> aligned_heap_range(
    vk::DeviceSize descriptor_size,
    vk::DeviceSize descriptor_count,
    vk::DeviceSize reserved_size,
    vk::DeviceSize max_size
  ) {
    vk::DeviceSize descriptors = 0;
    vk::DeviceSize total = 0;
    if (
      !checked_mul(descriptor_size, descriptor_count, descriptors)
      || !checked_add(descriptors, reserved_size, total)
    ) {
      return hierro::ResourceExhausted("descriptor heap size overflow");
    }
    if (total > max_size) {
      return hierro::ResourceExhausted("descriptor heap exceeds device maximum heap size");
    }
    return total;
  }

  struct HeapSlotSlice {
    size_t offset = 0;
    size_t size = 0;
    vk::HostAddressRangeEXT address_range {};
  };

  class DescriptorHeapBuffer {
  public:
    hierro::Status init(
      GpuContext& gpu,
      vk::DeviceSize descriptor_size,
      vk::DeviceSize descriptor_count,
      vk::DeviceSize reserved_size,
      vk::DeviceSize max_heap_size,
      vk::DeviceSize alignment,
      const char* debug_name
    ) {
      if (alignment == 0 || (alignment & (alignment - 1)) != 0) {
        return hierro::DeviceError(
          std::string(debug_name) + ": invalid heap address alignment"
        );
      }
      HIERRO_ASSIGN_OR_RETURN(
        this->range_size,
        aligned_heap_range(
          descriptor_size,
          descriptor_count,
          reserved_size,
          max_heap_size
        )
      );
      vk::DeviceSize buffer_size = 0;
      if (!checked_add(this->range_size, alignment - 1, buffer_size)) {
        return hierro::ResourceExhausted(
          std::string(debug_name) + ": aligned heap allocation overflows"
        );
      }
      HIERRO_ASSIGN_OR_RETURN(
        this->buffer,
        BufferInternal::init(
          gpu,
          vk::BufferCreateInfo()
            .setSize(buffer_size)
            .setUsage(
              vk::BufferUsageFlagBits::eDescriptorHeapEXT
              | vk::BufferUsageFlagBits::eShaderDeviceAddress
            )
            .setSharingMode(vk::SharingMode::eExclusive)
        )
      );
      if (this->buffer->mapped().empty()) {
        return hierro::DeviceError(
          std::string(debug_name) + ": heap buffer is not host-visible"
        );
      }
      const vk::DeviceSize address = this->buffer->get_address();
      if (
        address == 0
        || address > std::numeric_limits<vk::DeviceSize>::max() - (alignment - 1)
      ) {
        return hierro::DeviceError(
          std::string(debug_name) + ": invalid heap buffer device address"
        );
      }
      const vk::DeviceSize aligned_address = (address + alignment - 1) & ~(alignment - 1);
      this->base_offset = aligned_address - address;
      if (
        this->base_offset > this->buffer->size()
        || this->range_size > this->buffer->size() - this->base_offset
      ) {
        return hierro::Internal(
          std::string(debug_name) + ": aligned heap range exceeds buffer"
        );
      }
      this->descriptor_size = descriptor_size;
      this->descriptor_limit = descriptor_count;
      this->reserved_size = reserved_size;
      const std::string_view name(debug_name);
      const auto colon = name.find(':');
      this->heap_label = std::string(
        colon == std::string_view::npos ? name : name.substr(colon + 1)
      );
      gpu.device->set_name(this->buffer->buffer, debug_name);
      return hierro::Ok();
    }

    vk::BindHeapInfoEXT bind_info() const {
      return vk::BindHeapInfoEXT()
        .setHeapRange(
          { this->buffer->get_address() + this->base_offset, this->range_size }
        )
        .setReservedRangeOffset(this->range_size - this->reserved_size)
        .setReservedRangeSize(this->reserved_size);
    }

    hierro::StatusOr<HeapSlotSlice> resolve_slot(uint32_t index, const char* context) const {
      if (index >= this->descriptor_limit) {
        return hierro::ResourceExhausted(
          "DescriptorHeapBackend " + this->heap_label + " index out of range"
        );
      }
      auto mapped = this->buffer->mapped();
      if (mapped.empty()) {
        return hierro::NotInitialized(
          "DescriptorHeapBackend: " + this->heap_label + " heap unmapped"
        );
      }
      const size_t offset = static_cast<size_t>(this->base_offset)
        + size_t(index) * static_cast<size_t>(this->descriptor_size);
      const size_t size = static_cast<size_t>(this->descriptor_size);
      if (offset > mapped.size() || size > mapped.size() - offset) {
        return hierro::Internal(
          std::string("DescriptorHeapBackend: ") + context
          + " descriptor range exceeds mapped buffer"
        );
      }
      return HeapSlotSlice {
        offset,
        size,
        vk::HostAddressRangeEXT().setAddress(mapped.data() + offset).setSize(size),
      };
    }

    hierro::Status flush_slot(const HeapSlotSlice& slice) const {
      return this->buffer->flush(slice.offset, slice.size);
    }

    std::unique_ptr<BufferInternal> buffer;
    vk::DeviceSize base_offset = 0;
    vk::DeviceSize range_size = 0;
    vk::DeviceSize descriptor_size = 0;
    vk::DeviceSize descriptor_limit = 0;
    vk::DeviceSize reserved_size = 0;
    std::string heap_label;
  };

  vk::DescriptorSetAndBindingMappingEXT heap_mapping(
    uint32_t binding,
    vk::SpirvResourceTypeFlagBitsEXT resource,
    uint32_t stride
  ) {
    return vk::DescriptorSetAndBindingMappingEXT()
      .setDescriptorSet(0)
      .setFirstBinding(binding)
      .setBindingCount(1)
      .setResourceMask(vk::SpirvResourceTypeFlagsEXT(resource))
      .setSource(vk::DescriptorMappingSourceEXT::eHeapWithConstantOffset)
      .setSourceData(
        vk::DescriptorMappingSourceDataEXT(
          vk::DescriptorMappingSourceConstantOffsetEXT()
            .setHeapOffset(0)
            .setHeapArrayStride(stride)
        )
      );
  }

  class DescriptorHeapBackend final: public DescriptorBackend {
  public:
    explicit DescriptorHeapBackend(GpuContext& gpu) : gpu_(&gpu) {}

    hierro::Status init();

    uint32_t alloc_image(const Image& image) override;
    uint32_t alloc_storage_image(const Image& image) override;
    uint32_t alloc_sampler(vk::SamplerCreateInfo info) override;
    hierro::Status update_image(uint32_t index, const Image& image) override;
    hierro::Status update_storage_image(uint32_t index, const Image& image) override;
    void free_image(uint32_t index) override;
    void free_storage_image(uint32_t index) override;
    uint32_t
    alloc_acceleration_structure(const AccelerationStructure& acceleration_structure) override;
    hierro::Status update_acceleration_structure(
      uint32_t index,
      const AccelerationStructure& acceleration_structure
    ) override;
    void free_acceleration_structure(uint32_t index) override;

    void on_begin_command_buffer(vk::raii::CommandBuffer& command_buffer) override;
    void on_bind_pipeline(
      vk::raii::CommandBuffer& command_buffer,
      vk::PipelineBindPoint bind_point
    ) override;

    void push_data(vk::raii::CommandBuffer& command_buffer, const void* data, size_t size) override;

    hierro::StatusOr<std::filesystem::path>
    resolve_shader_path(const std::filesystem::path& path) const override;

    hierro::StatusOr<vk::raii::Pipeline>
    create_compute_pipeline(vk::ShaderModule shader_module, const char* entry_point) const override;

    hierro::StatusOr<vk::raii::Pipeline> create_graphics_pipeline(
      vk::GraphicsPipelineCreateInfo base_info,
      const vk::PipelineRenderingCreateInfo& rendering_info
    ) const override;

  private:
    uint32_t alloc_resource(vk::DescriptorType type, const Image& image);
    void free_resource(uint32_t index);
    hierro::Status write_resource(uint32_t index, vk::DescriptorType type, const Image& image);
    hierro::Status write_sampler(uint32_t index, vk::SamplerCreateInfo info);

    GpuContext* gpu_ = nullptr;
    vk::PhysicalDeviceDescriptorHeapPropertiesEXT properties_;
    DescriptorHeapBuffer resource_heap_;
    DescriptorHeapBuffer sampler_heap_;
    uint32_t sampler_index_ = 0;
    DescriptorSlotPool resource_slots_;
    std::array<vk::DescriptorSetAndBindingMappingEXT, 4> mappings_ {};
    uint32_t mapping_count_ = 0;
  };

  hierro::Status DescriptorHeapBackend::init() {
    auto properties = this->gpu_->device->physical_device.getProperties2<
      vk::PhysicalDeviceProperties2,
      vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();
    this->properties_ = properties.get<vk::PhysicalDeviceDescriptorHeapPropertiesEXT>();

    // The demo needs <10 descriptors; a full 64K resource heap would waste ~4MB VRAM.
    constexpr vk::DeviceSize resource_descriptor_limit = 2048;
    constexpr vk::DeviceSize sampler_descriptor_limit = 16;
    HIERRO_RETURN_IF_ERROR(this->resource_heap_.init(
      *this->gpu_,
      this->properties_.imageDescriptorSize,
      resource_descriptor_limit,
      this->properties_.minResourceHeapReservedRange,
      this->properties_.maxResourceHeapSize,
      this->properties_.resourceHeapAlignment,
      "heap:resource"
    ));
    HIERRO_RETURN_IF_ERROR(this->sampler_heap_.init(
      *this->gpu_,
      this->properties_.samplerDescriptorSize,
      sampler_descriptor_limit,
      this->properties_.minSamplerHeapReservedRange,
      this->properties_.maxSamplerHeapSize,
      this->properties_.samplerHeapAlignment,
      "heap:sampler"
    ));
    this->mappings_[0] = heap_mapping(
      0,
      vk::SpirvResourceTypeFlagBitsEXT::eSampledImage,
      static_cast<uint32_t>(this->resource_heap_.descriptor_size)
    );
    this->mappings_[1] = heap_mapping(
      1,
      vk::SpirvResourceTypeFlagBitsEXT::eReadWriteImage,
      static_cast<uint32_t>(this->resource_heap_.descriptor_size)
    );
    this->mappings_[2] = heap_mapping(
      2,
      vk::SpirvResourceTypeFlagBitsEXT::eSampler,
      static_cast<uint32_t>(this->sampler_heap_.descriptor_size)
    );
    this->mapping_count_ = 3;
    if (this->gpu_->device->ray_query_enabled) {
      this->mappings_[3] = heap_mapping(
        3,
        vk::SpirvResourceTypeFlagBitsEXT::eAccelerationStructure,
        static_cast<uint32_t>(this->resource_heap_.descriptor_size)
      );
      this->mapping_count_ = 4;
    }
    hierro::log::debug(
      "render",
      "DescriptorHeapBackend: imageSize={} samplerSize={} resHeap={} sampHeap={}",
      this->properties_.imageDescriptorSize,
      this->properties_.samplerDescriptorSize,
      this->resource_heap_.range_size,
      this->sampler_heap_.range_size
    );
    return hierro::Ok();
  }

  void DescriptorHeapBackend::on_begin_command_buffer(vk::raii::CommandBuffer& command_buffer) {
    command_buffer.bindResourceHeapEXT(this->resource_heap_.bind_info());
    command_buffer.bindSamplerHeapEXT(this->sampler_heap_.bind_info());
  }

  void DescriptorHeapBackend::on_bind_pipeline(
    vk::raii::CommandBuffer& command_buffer,
    vk::PipelineBindPoint bind_point
  ) {
    (void)command_buffer;
    (void)bind_point;
  }

  void DescriptorHeapBackend::push_data(
    vk::raii::CommandBuffer& command_buffer,
    const void* data,
    size_t size
  ) {
    command_buffer.pushDataEXT(vk::PushDataInfoEXT().setData({ data, size }));
  }

  hierro::StatusOr<std::filesystem::path>
  DescriptorHeapBackend::resolve_shader_path(const std::filesystem::path& path) const {
    return path;
  }

  hierro::StatusOr<vk::raii::Pipeline> DescriptorHeapBackend::create_compute_pipeline(
    vk::ShaderModule shader_module,
    const char* entry_point
  ) const {
    auto mapping_info = vk::ShaderDescriptorSetAndBindingMappingInfoEXT()
                          .setMappingCount(this->mapping_count_)
                          .setPMappings(this->mappings_.data());
    auto stage = vk::PipelineShaderStageCreateInfo()
                   .setStage(vk::ShaderStageFlagBits::eCompute)
                   .setModule(shader_module)
                   .setPName(entry_point)
                   .setPNext(&mapping_info);
    auto compute_info = vk::ComputePipelineCreateInfo().setStage(stage).setLayout(nullptr);
    auto flags2 = vk::PipelineCreateFlags2CreateInfoKHR().setFlags(
      vk::PipelineCreateFlagBits2KHR::eDescriptorHeapEXT
    );
    vk::StructureChain chain = { compute_info, flags2 };
    VK_ASSIGN_OR_RETURN(
      auto pipeline,
      this->gpu_->device->device
        .createComputePipeline(nullptr, chain.get<vk::ComputePipelineCreateInfo>())
    );
    return pipeline;
  }

  hierro::StatusOr<vk::raii::Pipeline> DescriptorHeapBackend::create_graphics_pipeline(
    vk::GraphicsPipelineCreateInfo base_info,
    const vk::PipelineRenderingCreateInfo& rendering_info
  ) const {
    std::vector<vk::PipelineShaderStageCreateInfo> stages;
    if (base_info.stageCount != 0 && base_info.pStages != nullptr) {
      stages.assign(base_info.pStages, base_info.pStages + base_info.stageCount);
    }
    std::vector<vk::ShaderDescriptorSetAndBindingMappingInfoEXT> mapping_infos(stages.size());
    for (size_t i = 0; i < stages.size(); ++i) {
      mapping_infos[i]
        .setPNext(stages[i].pNext)
        .setMappingCount(this->mapping_count_)
        .setPMappings(this->mappings_.data());
      stages[i].pNext = &mapping_infos[i];
    }
    auto pipeline_info = base_info
                           .setStageCount(static_cast<uint32_t>(stages.size()))
                           .setPStages(stages.empty() ? nullptr : stages.data())
                           .setLayout(nullptr);
    auto flags2 = vk::PipelineCreateFlags2CreateInfoKHR().setFlags(
      vk::PipelineCreateFlagBits2KHR::eDescriptorHeapEXT
    );
    vk::StructureChain chain = { pipeline_info, rendering_info, flags2 };
    VK_ASSIGN_OR_RETURN(
      auto pipeline,
      this->gpu_->device->device
        .createGraphicsPipeline(nullptr, chain.get<vk::GraphicsPipelineCreateInfo>())
    );
    return pipeline;
  }

  uint32_t DescriptorHeapBackend::alloc_image(const Image& image) {
    return this->alloc_resource(vk::DescriptorType::eSampledImage, image);
  }

  uint32_t DescriptorHeapBackend::alloc_storage_image(const Image& image) {
    return this->alloc_resource(vk::DescriptorType::eStorageImage, image);
  }

  uint32_t DescriptorHeapBackend::alloc_resource(vk::DescriptorType type, const Image& image) {
    const uint32_t index = this->resource_slots_.allocate(this->resource_heap_.descriptor_limit);
    if (index == UINT32_MAX) {
      hierro::log::error(
        "render",
        "DescriptorHeapBackend resource overflow (limit {})",
        this->resource_heap_.descriptor_limit
      );
      return UINT32_MAX;
    }
    auto status = this->write_resource(index, type, image);
    if (!status) {
      this->resource_slots_.release(index);
      hierro::log::error(
        "render",
        "DescriptorHeapBackend resource write failed: {}",
        status.error().message
      );
      return UINT32_MAX;
    }
    return index;
  }

  void DescriptorHeapBackend::free_resource(uint32_t index) {
    this->resource_slots_.release(index);
  }

  void DescriptorHeapBackend::free_image(uint32_t index) {
    this->free_resource(index);
  }

  void DescriptorHeapBackend::free_storage_image(uint32_t index) {
    this->free_resource(index);
  }

  uint32_t DescriptorHeapBackend::alloc_acceleration_structure(
    const AccelerationStructure& acceleration_structure
  ) {
    if (!this->gpu_->device->ray_query_enabled) {
      return UINT32_MAX;
    }
    const uint32_t index = this->resource_slots_.allocate(this->resource_heap_.descriptor_limit);
    if (index == UINT32_MAX) {
      return UINT32_MAX;
    }
    auto status = this->update_acceleration_structure(index, acceleration_structure);
    if (!status) {
      this->resource_slots_.release(index);
      return UINT32_MAX;
    }
    return index;
  }

  hierro::Status DescriptorHeapBackend::update_acceleration_structure(
    uint32_t index,
    const AccelerationStructure& acceleration_structure
  ) {
    if (
      !this->gpu_->device->ray_query_enabled
      || index >= this->resource_heap_.descriptor_limit
    ) {
      return hierro::InvalidArgument(
        "DescriptorHeapBackend::update_acceleration_structure: invalid slot"
      );
    }
    HIERRO_ASSIGN_OR_RETURN(
      const auto slice,
      this->resource_heap_.resolve_slot(index, "acceleration")
    );
    auto address_range =
      vk::DeviceAddressRangeKHR().setAddress(acceleration_structure.address()).setSize(1);
    auto descriptor_data = vk::ResourceDescriptorDataEXT().setPAddressRange(&address_range);
    auto descriptor_info = vk::ResourceDescriptorInfoEXT()
                             .setType(vk::DescriptorType::eAccelerationStructureKHR)
                             .setData(descriptor_data);
    VK_RETURN_IF_ERROR(this->gpu_->device->device.writeResourceDescriptorsEXT(
      { descriptor_info },
      { slice.address_range }
    ));
    return this->resource_heap_.flush_slot(slice);
  }

  void DescriptorHeapBackend::free_acceleration_structure(uint32_t index) {
    this->resource_slots_.release(index);
  }

  hierro::Status DescriptorHeapBackend::write_resource(
    uint32_t index,
    vk::DescriptorType type,
    const Image& image
  ) {
    HIERRO_ASSIGN_OR_RETURN(
      const auto slice,
      this->resource_heap_.resolve_slot(index, "resource")
    );
    auto layout = type == vk::DescriptorType::eStorageImage
      ? vk::ImageLayout::eGeneral
      : vk::ImageLayout::eShaderReadOnlyOptimal;
    auto image_descriptor =
      vk::ImageDescriptorInfoEXT().setPView(&image.image_view_info).setLayout(layout);
    auto descriptor_data = vk::ResourceDescriptorDataEXT().setPImage(&image_descriptor);
    auto descriptor_info = vk::ResourceDescriptorInfoEXT().setType(type).setData(descriptor_data);
    VK_RETURN_IF_ERROR(this->gpu_->device->device.writeResourceDescriptorsEXT(
      { descriptor_info },
      { slice.address_range }
    ));
    // Host writes require a flush on non-coherent memory.
    return this->resource_heap_.flush_slot(slice);
  }

  hierro::Status DescriptorHeapBackend::update_image(uint32_t index, const Image& image) {
    if (!this->resource_slots_.contains(index)) {
      return hierro::InvalidArgument("DescriptorHeapBackend::update_image: slot was not allocated");
    }
    return this->write_resource(index, vk::DescriptorType::eSampledImage, image);
  }

  hierro::Status DescriptorHeapBackend::update_storage_image(uint32_t index, const Image& image) {
    if (!this->resource_slots_.contains(index)) {
      return hierro::InvalidArgument(
        "DescriptorHeapBackend::update_storage_image: slot was not allocated"
      );
    }
    return this->write_resource(index, vk::DescriptorType::eStorageImage, image);
  }

  uint32_t DescriptorHeapBackend::alloc_sampler(vk::SamplerCreateInfo info) {
    if (auto cached = this->cached_sampler(info)) {
      return *cached;
    }
    if (this->sampler_index_ >= this->sampler_heap_.descriptor_limit) {
      hierro::log::error(
        "render",
        "DescriptorHeapBackend sampler overflow (limit {})",
        this->sampler_heap_.descriptor_limit
      );
      return UINT32_MAX;
    }
    const uint32_t index = this->sampler_index_++;
    auto status = this->write_sampler(index, info);
    if (!status) {
      --this->sampler_index_;
      hierro::log::error(
        "render",
        "DescriptorHeapBackend sampler write failed: {}",
        status.error().message
      );
      return UINT32_MAX;
    }
    this->remember_sampler(info, index);
    return index;
  }

  hierro::Status DescriptorHeapBackend::write_sampler(uint32_t index, vk::SamplerCreateInfo info) {
    HIERRO_ASSIGN_OR_RETURN(
      const auto slice,
      this->sampler_heap_.resolve_slot(index, "sampler")
    );
    VK_RETURN_IF_ERROR(
      this->gpu_->device->device.writeSamplerDescriptorsEXT({ info }, { slice.address_range })
    );
    return this->sampler_heap_.flush_slot(slice);
  }

} // namespace

hierro::StatusOr<std::unique_ptr<DescriptorBackend>>
create_descriptor_heap_backend(GpuContext& gpu) {
  auto backend = std::make_unique<DescriptorHeapBackend>(gpu);
  HIERRO_RETURN_IF_ERROR(backend->init());
  return backend;
}

} // namespace hierro
