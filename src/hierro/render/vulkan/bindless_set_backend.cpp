#include "descriptor_backend_internal.hpp"
#include "hierro/render/vulkan/device.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/gpu_context.hpp"
#include "hierro/core/status.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/native/vulkan.hpp"
#include <array>
#include <spdlog/spdlog.h>

namespace hierro {
namespace {
  constexpr uint32_t kSampledBinding = 0;
  constexpr uint32_t kStorageBinding = 1;
  constexpr uint32_t kSamplerBinding = 2;
  constexpr uint32_t kTlasBinding = 3;
  constexpr uint32_t kTlasDescriptorLimit = 16;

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
    uint32_t resource_index_ = 0;
    uint32_t sampler_index_ = 0;
    uint32_t tlas_index_ = 0;
    std::vector<uint32_t> free_resource_slots_;
    std::vector<bool> allocated_slots_;
    std::vector<bool> tlas_allocated_;
    std::vector<uint32_t> free_tlas_slots_;
  };

  hierro::Status BindlessSetBackend::init() {
    auto& device = this->gpu_->device->device;

    std::vector<vk::DescriptorSetLayoutBinding> bindings = {
      vk::DescriptorSetLayoutBinding()
        .setBinding(kSampledBinding)
        .setDescriptorType(vk::DescriptorType::eSampledImage)
        .setDescriptorCount(this->resource_descriptor_limit_)
        .setStageFlags(
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
          | vk::ShaderStageFlagBits::eCompute
        ),
      vk::DescriptorSetLayoutBinding()
        .setBinding(kStorageBinding)
        .setDescriptorType(vk::DescriptorType::eStorageImage)
        .setDescriptorCount(this->resource_descriptor_limit_)
        .setStageFlags(
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
          | vk::ShaderStageFlagBits::eCompute
        ),
      vk::DescriptorSetLayoutBinding()
        .setBinding(kSamplerBinding)
        .setDescriptorType(vk::DescriptorType::eSampler)
        .setDescriptorCount(this->sampler_descriptor_limit_)
        .setStageFlags(
          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
          | vk::ShaderStageFlagBits::eCompute
        ),
    };
    std::vector<vk::DescriptorBindingFlags> binding_flags = {
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
      vk::DescriptorBindingFlagBits::ePartiallyBound
        | vk::DescriptorBindingFlagBits::eUpdateAfterBind,
    };
    if (this->gpu_->device->ray_query_enabled) {
      bindings.push_back(
        vk::DescriptorSetLayoutBinding()
          .setBinding(kTlasBinding)
          .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
          .setDescriptorCount(kTlasDescriptorLimit)
          .setStageFlags(vk::ShaderStageFlagBits::eCompute)
      );
      vk::DescriptorBindingFlags tlas_flags = vk::DescriptorBindingFlagBits::ePartiallyBound;
      if (this->gpu_->device->acceleration_structure_update_after_bind) {
        tlas_flags |= vk::DescriptorBindingFlagBits::eUpdateAfterBind;
      }
      binding_flags.push_back(tlas_flags);
    }
    auto binding_flags_info =
      vk::DescriptorSetLayoutBindingFlagsCreateInfo().setBindingFlags(binding_flags);

    VK_ASSIGN_OR_RETURN(
      this->bindless_set_layout_,
      device.createDescriptorSetLayout(
        vk::DescriptorSetLayoutCreateInfo()
          .setFlags(vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool)
          .setPNext(&binding_flags_info)
          .setBindings(bindings)
      )
    );

    std::vector<vk::DescriptorPoolSize> pool_sizes = {
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eSampledImage)
        .setDescriptorCount(this->resource_descriptor_limit_),
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eStorageImage)
        .setDescriptorCount(this->resource_descriptor_limit_),
      vk::DescriptorPoolSize()
        .setType(vk::DescriptorType::eSampler)
        .setDescriptorCount(this->sampler_descriptor_limit_),
    };
    if (this->gpu_->device->ray_query_enabled) {
      pool_sizes.push_back(
        vk::DescriptorPoolSize()
          .setType(vk::DescriptorType::eAccelerationStructureKHR)
          .setDescriptorCount(kTlasDescriptorLimit)
      );
    }
    VK_ASSIGN_OR_RETURN(
      this->bindless_pool_,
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

    const std::array<vk::DescriptorSetLayout, 1> set_layouts { *this->bindless_set_layout_ };
    VK_ASSIGN_OR_RETURN(
      auto sets,
      device.allocateDescriptorSets(
        vk::DescriptorSetAllocateInfo()
          .setDescriptorPool(*this->bindless_pool_)
          .setSetLayouts(set_layouts)
      )
    );
    if (sets.empty()) {
      return hierro::Internal("BindlessSetBackend: descriptor set allocation returned no sets");
    }
    this->bindless_set_ = std::move(sets.front());

    auto push_range = vk::PushConstantRange()
                        .setStageFlags(
                          vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment
                          | vk::ShaderStageFlagBits::eCompute
                        )
                        .setOffset(0)
                        .setSize(128);
    VK_ASSIGN_OR_RETURN(
      this->bindless_pipeline_layout_,
      device.createPipelineLayout(
        vk::PipelineLayoutCreateInfo().setSetLayouts(set_layouts).setPushConstantRanges(push_range)
      )
    );

    spdlog::debug(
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
    auto bindless = path;
    bindless.replace_extension(".bindless.spv");
    std::error_code error;
    if (!std::filesystem::exists(bindless, error)) {
      return hierro::NotFound(
        "bindless shader not found: " + bindless.string()
        + " (the device selected the bindless descriptor set backend; "
          "rebuild the shaders so the .bindless.spv variant is generated)"
      );
    }
    return bindless;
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
    uint32_t index = 0;
    if (!this->free_resource_slots_.empty()) {
      index = this->free_resource_slots_.back();
      this->free_resource_slots_.pop_back();
    } else {
      if (this->resource_index_ >= this->resource_descriptor_limit_) {
        spdlog::error(
          "BindlessSetBackend resource overflow (limit {})",
          this->resource_descriptor_limit_
        );
        return UINT32_MAX;
      }
      index = this->resource_index_++;
    }
    if (this->allocated_slots_.size() <= index) {
      this->allocated_slots_.resize(index + 1, false);
    }
    auto status = this->write_resource(index, type, image);
    if (!status) {
      this->free_resource_slots_.push_back(index);
      spdlog::error("BindlessSetBackend resource write failed: {}", status.error().message);
      return UINT32_MAX;
    }
    this->allocated_slots_[index] = true;
    return index;
  }

  void BindlessSetBackend::free_resource(uint32_t index) {
    if (
      index == UINT32_MAX || index >= this->allocated_slots_.size()
      || !this->allocated_slots_[index]
    ) {
      return;
    }
    this->allocated_slots_[index] = false;
    this->free_resource_slots_.push_back(index);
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
    uint32_t index = 0;
    if (!this->free_tlas_slots_.empty()) {
      index = this->free_tlas_slots_.back();
      this->free_tlas_slots_.pop_back();
    } else {
      if (this->tlas_index_ >= kTlasDescriptorLimit) {
        spdlog::error("BindlessSetBackend TLAS overflow (limit {})", kTlasDescriptorLimit);
        return UINT32_MAX;
      }
      index = this->tlas_index_++;
    }
    if (this->tlas_allocated_.size() <= index) {
      this->tlas_allocated_.resize(index + 1, false);
    }
    auto status = this->update_acceleration_structure(index, acceleration_structure);
    if (!status) {
      spdlog::error("BindlessSetBackend TLAS write failed: {}", status.error().message);
      return UINT32_MAX;
    }
    this->tlas_allocated_[index] = true;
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
      hierro::native::vulkan::acceleration_structure_handle(acceleration_structure)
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
    if (index >= this->tlas_allocated_.size() || !this->tlas_allocated_[index]) {
      return;
    }
    this->tlas_allocated_[index] = false;
    this->free_tlas_slots_.push_back(index);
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
      vk::DescriptorImageInfo().setImageView(*image.image_view).setImageLayout(layout);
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
    if (index >= this->allocated_slots_.size() || !this->allocated_slots_[index]) {
      return hierro::InvalidArgument("BindlessSetBackend::update_image: slot was not allocated");
    }
    return this->write_resource(index, vk::DescriptorType::eSampledImage, image);
  }

  hierro::Status BindlessSetBackend::update_storage_image(uint32_t index, const Image& image) {
    if (index >= this->allocated_slots_.size() || !this->allocated_slots_[index]) {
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
      spdlog::error(
        "BindlessSetBackend sampler overflow (limit {})",
        this->sampler_descriptor_limit_
      );
      return UINT32_MAX;
    }
    const uint32_t index = this->sampler_index_++;
    auto status = this->write_sampler(index, info);
    if (!status) {
      --this->sampler_index_;
      spdlog::error("BindlessSetBackend sampler write failed: {}", status.error().message);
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
  RETURN_IF_ERROR(backend->init());
  return backend;
}

} // namespace hierro
