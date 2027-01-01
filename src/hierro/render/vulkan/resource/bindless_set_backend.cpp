#include "descriptor_backend_internal.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/rhi/acceleration_structure.hpp"
#include <array>

namespace hierro {
namespace {
  constexpr uint32_t kSampledBinding = 0;
  constexpr uint32_t kStorageBinding = 1;
  constexpr uint32_t kSamplerBinding = 2;
  constexpr uint32_t kTlasBinding = 3;
  constexpr uint32_t kTlasDescriptorLimit = 16;

  hierro::StatusOr<vk::raii::DescriptorSetLayout> create_bindless_set_layout(
    GpuContext& gpu,
    uint32_t resource_descriptor_limit,
    uint32_t sampler_descriptor_limit
  ) {
    auto& device = gpu.device->device;
    const auto stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
      | vk::ShaderStageFlagBits::eCompute;
    std::vector<vk::DescriptorSetLayoutBinding> bindings = {
      vk::DescriptorSetLayoutBinding()
        .setBinding(kSampledBinding)
        .setDescriptorType(vk::DescriptorType::eSampledImage)
        .setDescriptorCount(resource_descriptor_limit)
        .setStageFlags(stages),
      vk::DescriptorSetLayoutBinding()
        .setBinding(kStorageBinding)
        .setDescriptorType(vk::DescriptorType::eStorageImage)
        .setDescriptorCount(resource_descriptor_limit)
        .setStageFlags(stages),
      vk::DescriptorSetLayoutBinding()
        .setBinding(kSamplerBinding)
        .setDescriptorType(vk::DescriptorType::eSampler)
        .setDescriptorCount(sampler_descriptor_limit)
        .setStageFlags(stages),
    };
    std::vector<vk::DescriptorBindingFlags> binding_flags = {
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
    };
    if (gpu.device->ray_query_enabled) {
      bindings.push_back(
        vk::DescriptorSetLayoutBinding()
          .setBinding(kTlasBinding)
          .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
          .setDescriptorCount(kTlasDescriptorLimit)
          .setStageFlags(vk::ShaderStageFlagBits::eCompute)
      );
      vk::DescriptorBindingFlags tlas_flags = vk::DescriptorBindingFlagBits::ePartiallyBound;
      if (gpu.device->acceleration_structure_update_after_bind) {
        tlas_flags |= vk::DescriptorBindingFlagBits::eUpdateAfterBind;
      }
      binding_flags.push_back(tlas_flags);
    }
    auto binding_flags_info =
      vk::DescriptorSetLayoutBindingFlagsCreateInfo().setBindingFlags(binding_flags);
    VK_ASSIGN_OR_RETURN(
      auto layout,
      device.createDescriptorSetLayout(
        vk::DescriptorSetLayoutCreateInfo()
          .setFlags(vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool)
          .setPNext(&binding_flags_info)
          .setBindings(bindings)
      )
    );
    return layout;
  }

  hierro::StatusOr<vk::raii::DescriptorPool> create_bindless_descriptor_pool(
    GpuContext& gpu,
    uint32_t resource_descriptor_limit,
    uint32_t sampler_descriptor_limit
  ) {
    auto& device = gpu.device->device;
    std::vector<vk::DescriptorPoolSize> pool_sizes = {
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eSampledImage)
        .setDescriptorCount(resource_descriptor_limit),
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eStorageImage)
        .setDescriptorCount(resource_descriptor_limit),
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eSampler)
        .setDescriptorCount(sampler_descriptor_limit),
    };
    if (gpu.device->ray_query_enabled) {
      pool_sizes.push_back(
        vk::DescriptorPoolSize()
          .setType(vk::DescriptorType::eAccelerationStructureKHR)
          .setDescriptorCount(kTlasDescriptorLimit)
      );
    }
    VK_ASSIGN_OR_RETURN(
      auto pool,
      device.createDescriptorPool(
        vk::DescriptorPoolCreateInfo()
          .setFlags(
            vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind
            | vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet
          )
          .setMaxSets(1)
          .setPoolSizes(pool_sizes)
      )
    );
    return pool;
  }

  hierro::StatusOr<vk::raii::DescriptorSet> allocate_bindless_descriptor_set(
    GpuContext& gpu,
    const vk::raii::DescriptorPool& pool,
    const vk::raii::DescriptorSetLayout& layout
  ) {
    const std::array<vk::DescriptorSetLayout, 1> set_layouts { *layout };
    VK_ASSIGN_OR_RETURN(
      auto sets,
      gpu.device->device.allocateDescriptorSets(
        vk::DescriptorSetAllocateInfo().setDescriptorPool(*pool).setSetLayouts(set_layouts)
      )
    );
    if (sets.empty()) {
      return hierro::Internal("BindlessSetBackend: descriptor set allocation returned no sets");
    }
    return std::move(sets.front());
  }

  hierro::StatusOr<vk::raii::PipelineLayout> create_bindless_pipeline_layout(
    GpuContext& gpu,
    const vk::raii::DescriptorSetLayout& layout
  ) {
    auto& device = gpu.device->device;
    const std::array<vk::DescriptorSetLayout, 1> set_layouts { *layout };
    auto push_range = vk::PushConstantRange()
                        .setStageFlags(
                          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
                          | vk::ShaderStageFlagBits::eCompute
                        )
                        .setOffset(0)
                        .setSize(128);
    VK_ASSIGN_OR_RETURN(
      auto pipeline_layout,
      device.createPipelineLayout(
        vk::PipelineLayoutCreateInfo().setSetLayouts(set_layouts).setPushConstantRanges(push_range)
      )
    );
    return pipeline_layout;
  }

  class BindlessSetBackend final: public DescriptorBackend {
  public:
    explicit BindlessSetBackend(GpuContext& gpu) : gpu_(&gpu) {}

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
    std::vector<vk::raii::Sampler> owned_samplers_;
    vk::raii::DescriptorSetLayout bindless_set_layout_ = nullptr;
    vk::raii::DescriptorPool bindless_pool_ = nullptr;
    vk::raii::DescriptorSet bindless_set_ = nullptr;
    vk::raii::PipelineLayout bindless_pipeline_layout_ = nullptr;
    uint32_t resource_descriptor_limit_ = 2048;
    uint32_t sampler_descriptor_limit_ = 16;
    uint32_t sampler_index_ = 0;
    DescriptorSlotPool resource_slots_;
    DescriptorSlotPool tlas_slots_;
  };

  hierro::Status BindlessSetBackend::init() {
    HIERRO_ASSIGN_OR_RETURN(
      this->bindless_set_layout_,
      create_bindless_set_layout(
        *this->gpu_,
        this->resource_descriptor_limit_,
        this->sampler_descriptor_limit_
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->bindless_pool_,
      create_bindless_descriptor_pool(
        *this->gpu_,
        this->resource_descriptor_limit_,
        this->sampler_descriptor_limit_
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->bindless_set_,
      allocate_bindless_descriptor_set(
        *this->gpu_,
        this->bindless_pool_,
        this->bindless_set_layout_
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      this->bindless_pipeline_layout_,
      create_bindless_pipeline_layout(*this->gpu_, this->bindless_set_layout_)
    );

    hierro::log::debug(
      "render",
      "BindlessSetBackend: set 0 (sampled={}, storage={}, samplers={})",
      this->resource_descriptor_limit_,
      this->resource_descriptor_limit_,
      this->sampler_descriptor_limit_
    );
    return hierro::Ok();
  }

  void BindlessSetBackend::on_begin_command_buffer(vk::raii::CommandBuffer& command_buffer) {
    (void)command_buffer;
  }

  void BindlessSetBackend::on_bind_pipeline(
    vk::raii::CommandBuffer& command_buffer,
    vk::PipelineBindPoint bind_point
  ) {
    const std::array<vk::DescriptorSet, 1> descriptor_sets { *this->bindless_set_ };
    command_buffer
      .bindDescriptorSets(bind_point, *this->bindless_pipeline_layout_, 0, descriptor_sets, {});
  }

  void BindlessSetBackend::push_data(
    vk::raii::CommandBuffer& command_buffer,
    const void* data,
    size_t size
  ) {
    const auto stages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
      | vk::ShaderStageFlagBits::eCompute;
    command_buffer.pushConstants(
      *this->bindless_pipeline_layout_,
      stages,
      0,
      static_cast<uint32_t>(size),
      data
    );
  }

  hierro::StatusOr<std::filesystem::path>
  BindlessSetBackend::resolve_shader_path(const std::filesystem::path& path) const {
    return path;
  }

  hierro::StatusOr<vk::raii::Pipeline> BindlessSetBackend::create_compute_pipeline(
    vk::ShaderModule shader_module,
    const char* entry_point
  ) const {
    auto stage = vk::PipelineShaderStageCreateInfo()
                   .setStage(vk::ShaderStageFlagBits::eCompute)
                   .setModule(shader_module)
                   .setPName(entry_point);
    auto compute_info =
      vk::ComputePipelineCreateInfo().setStage(stage).setLayout(*this->bindless_pipeline_layout_);
    VK_ASSIGN_OR_RETURN(
      auto pipeline,
      this->gpu_->device->device.createComputePipeline(nullptr, compute_info)
    );
    return pipeline;
  }

  hierro::StatusOr<vk::raii::Pipeline> BindlessSetBackend::create_graphics_pipeline(
    vk::GraphicsPipelineCreateInfo base_info,
    const vk::PipelineRenderingCreateInfo& rendering_info
  ) const {
    auto pipeline_info = base_info.setLayout(*this->bindless_pipeline_layout_);
    vk::StructureChain chain = { pipeline_info, rendering_info };
    VK_ASSIGN_OR_RETURN(
      auto pipeline,
      this->gpu_->device->device
        .createGraphicsPipeline(nullptr, chain.get<vk::GraphicsPipelineCreateInfo>())
    );
    return pipeline;
  }

  uint32_t BindlessSetBackend::alloc_image(const Image& image) {
    return this->alloc_resource(vk::DescriptorType::eSampledImage, image);
  }

  uint32_t BindlessSetBackend::alloc_storage_image(const Image& image) {
    return this->alloc_resource(vk::DescriptorType::eStorageImage, image);
  }

  uint32_t BindlessSetBackend::alloc_resource(vk::DescriptorType type, const Image& image) {
    const uint32_t index = this->resource_slots_.allocate(this->resource_descriptor_limit_);
    if (index == UINT32_MAX) {
      hierro::log::error(
        "render",
        "BindlessSetBackend resource overflow (limit {})",
        this->resource_descriptor_limit_
      );
      return UINT32_MAX;
    }
    auto status = this->write_resource(index, type, image);
    if (!status) {
      this->resource_slots_.release(index);
      hierro::log::error(
        "render",
        "BindlessSetBackend resource write failed: {}",
        status.error().message
      );
      return UINT32_MAX;
    }
    return index;
  }

  void BindlessSetBackend::free_resource(uint32_t index) {
    this->resource_slots_.release(index);
  }

  void BindlessSetBackend::free_image(uint32_t index) {
    this->free_resource(index);
  }

  void BindlessSetBackend::free_storage_image(uint32_t index) {
    this->free_resource(index);
  }

  uint32_t BindlessSetBackend::alloc_acceleration_structure(
    const AccelerationStructure& acceleration_structure
  ) {
    if (!this->gpu_->device->ray_query_enabled) {
      return UINT32_MAX;
    }
    const uint32_t index = this->tlas_slots_.allocate(kTlasDescriptorLimit);
    if (index == UINT32_MAX) {
      return UINT32_MAX;
    }
    auto status = this->update_acceleration_structure(index, acceleration_structure);
    if (!status) {
      this->tlas_slots_.release(index);
      return UINT32_MAX;
    }
    return index;
  }

  hierro::Status BindlessSetBackend::update_acceleration_structure(
    uint32_t index,
    const AccelerationStructure& acceleration_structure
  ) {
    if (!this->gpu_->device->ray_query_enabled || index >= kTlasDescriptorLimit) {
      return hierro::InvalidArgument(
        "BindlessSetBackend::update_acceleration_structure: invalid slot"
      );
    }
    const std::array structures {
      acceleration_structure_handle(acceleration_structure)
    };
    auto as_info =
      vk::WriteDescriptorSetAccelerationStructureKHR().setAccelerationStructures(structures);
    const std::array writes {
      vk::WriteDescriptorSet()
        .setPNext(&as_info)
        .setDstSet(*this->bindless_set_)
        .setDstBinding(kTlasBinding)
        .setDstArrayElement(index)
        .setDescriptorCount(1)
        .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR),
    };
    this->gpu_->device->device.updateDescriptorSets(writes, {});
    return hierro::Ok();
  }

  void BindlessSetBackend::free_acceleration_structure(uint32_t index) {
    this->tlas_slots_.release(index);
  }

  hierro::Status
  BindlessSetBackend::write_resource(uint32_t index, vk::DescriptorType type, const Image& image) {
    if (index >= this->resource_descriptor_limit_) {
      return hierro::ResourceExhausted("BindlessSetBackend resource index out of range");
    }
    auto layout = type == vk::DescriptorType::eStorageImage
      ? vk::ImageLayout::eGeneral
      : vk::ImageLayout::eShaderReadOnlyOptimal;
    auto image_info =
      vk::DescriptorImageInfo().setImageView(image.view_handle()).setImageLayout(layout);
    const uint32_t binding =
      type == vk::DescriptorType::eStorageImage ? kStorageBinding : kSampledBinding;
    const std::array writes {
      vk::WriteDescriptorSet()
        .setDstSet(*this->bindless_set_)
        .setDstBinding(binding)
        .setDstArrayElement(index)
        .setDescriptorCount(1)
        .setDescriptorType(type)
        .setPImageInfo(&image_info),
    };
    this->gpu_->device->device.updateDescriptorSets(writes, {});
    return hierro::Ok();
  }

  hierro::Status BindlessSetBackend::update_image(uint32_t index, const Image& image) {
    if (!this->resource_slots_.contains(index)) {
      return hierro::InvalidArgument("BindlessSetBackend::update_image: slot was not allocated");
    }
    return this->write_resource(index, vk::DescriptorType::eSampledImage, image);
  }

  hierro::Status BindlessSetBackend::update_storage_image(uint32_t index, const Image& image) {
    if (!this->resource_slots_.contains(index)) {
      return hierro::InvalidArgument(
        "BindlessSetBackend::update_storage_image: slot was not allocated"
      );
    }
    return this->write_resource(index, vk::DescriptorType::eStorageImage, image);
  }

  uint32_t BindlessSetBackend::alloc_sampler(vk::SamplerCreateInfo info) {
    if (auto cached = this->cached_sampler(info)) {
      return *cached;
    }
    if (this->sampler_index_ >= this->sampler_descriptor_limit_) {
      hierro::log::error(
        "render",
        "BindlessSetBackend sampler overflow (limit {})",
        this->sampler_descriptor_limit_
      );
      return UINT32_MAX;
    }
    const uint32_t index = this->sampler_index_++;
    auto status = this->write_sampler(index, info);
    if (!status) {
      --this->sampler_index_;
      hierro::log::error(
        "render",
        "BindlessSetBackend sampler write failed: {}",
        status.error().message
      );
      return UINT32_MAX;
    }
    this->remember_sampler(info, index);
    return index;
  }

  hierro::Status BindlessSetBackend::write_sampler(uint32_t index, vk::SamplerCreateInfo info) {
    if (index >= this->sampler_descriptor_limit_) {
      return hierro::ResourceExhausted("BindlessSetBackend sampler index out of range");
    }
    VK_ASSIGN_OR_RETURN(auto sampler, this->gpu_->device->device.createSampler(info));
    this->owned_samplers_.emplace_back(std::move(sampler));
    auto sampler_info = vk::DescriptorImageInfo().setSampler(*this->owned_samplers_.back());
    const std::array writes {
      vk::WriteDescriptorSet()
        .setDstSet(*this->bindless_set_)
        .setDstBinding(kSamplerBinding)
        .setDstArrayElement(index)
        .setDescriptorCount(1)
        .setDescriptorType(vk::DescriptorType::eSampler)
        .setPImageInfo(&sampler_info),
    };
    this->gpu_->device->device.updateDescriptorSets(writes, {});
    return hierro::Ok();
  }

} // namespace

hierro::StatusOr<std::unique_ptr<DescriptorBackend>> create_bindless_set_backend(GpuContext& gpu) {
  auto backend = std::make_unique<BindlessSetBackend>(gpu);
  HIERRO_RETURN_IF_ERROR(backend->init());
  return backend;
}

} // namespace hierro
