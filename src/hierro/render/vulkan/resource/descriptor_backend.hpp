#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/rhi/texture.hpp"
#include "hierro/core/base/status.hpp"

namespace hierro {

class GpuContext;
class Image;
class AccelerationStructure;

// Uniform binding-model interface. Device probing decides which implementation
// is created; every other subsystem talks to this class only.
class DescriptorBackend {
public:
  virtual ~DescriptorBackend() = default;

  static hierro::StatusOr<std::unique_ptr<DescriptorBackend>> create(GpuContext& gpu);

  // Resource and sampler slot management (a future free-list only touches this layer).
  virtual uint32_t alloc_image(const Image& image) = 0;
  virtual uint32_t alloc_storage_image(const Image& image) = 0;
  virtual uint32_t alloc_sampler(vk::SamplerCreateInfo info) = 0;
  virtual hierro::Status update_image(uint32_t index, const Image& image) = 0;
  virtual hierro::Status update_storage_image(uint32_t index, const Image& image) = 0;
  virtual void free_image(uint32_t index) = 0;
  virtual void free_storage_image(uint32_t index) = 0;

  // Optional RT descriptor slots. Backends without ray-query support return
  // UINT32_MAX and reject updates.
  virtual uint32_t
  alloc_acceleration_structure(const AccelerationStructure& acceleration_structure) = 0;
  virtual hierro::Status update_acceleration_structure(
    uint32_t index,
    const AccelerationStructure& acceleration_structure
  ) = 0;
  virtual void free_acceleration_structure(uint32_t index) = 0;
  TextureHandles alloc_texture(Texture& texture);

  // Command-buffer binding hooks: either a no-op or the backend's real binding.
  virtual void on_begin_command_buffer(vk::raii::CommandBuffer& command_buffer) = 0;
  virtual void
  on_bind_pipeline(vk::raii::CommandBuffer& command_buffer, vk::PipelineBindPoint bind_point) = 0;

  virtual void
  push_data(vk::raii::CommandBuffer& command_buffer, const void* data, size_t size) = 0;

  virtual hierro::StatusOr<std::filesystem::path>
  resolve_shader_path(const std::filesystem::path& path) const = 0;

  virtual hierro::StatusOr<vk::raii::Pipeline>
  create_compute_pipeline(vk::ShaderModule shader_module, const char* entry_point) const = 0;

  virtual hierro::StatusOr<vk::raii::Pipeline> create_graphics_pipeline(
    vk::GraphicsPipelineCreateInfo base_info,
    const vk::PipelineRenderingCreateInfo& rendering_info
  ) const = 0;

protected:
  // Shared free-list allocator for descriptor-table slots. Backends provide
  // the actual descriptor write and call release() when it fails.
  class DescriptorSlotPool {
  public:
    uint32_t allocate(uint32_t limit) {
      uint32_t index = 0;
      if (!this->free_slots_.empty()) {
        index = this->free_slots_.back();
        this->free_slots_.pop_back();
      } else {
        if (this->next_ >= limit) {
          return UINT32_MAX;
        }
        index = this->next_++;
      }
      if (this->allocated_.size() <= index) {
        this->allocated_.resize(index + 1, false);
      }
      this->allocated_[index] = true;
      return index;
    }

    void release(uint32_t index) {
      if (index == UINT32_MAX || index >= this->allocated_.size() || !this->allocated_[index]) {
        return;
      }
      this->allocated_[index] = false;
      this->free_slots_.push_back(index);
    }

    bool contains(uint32_t index) const {
      return index < this->allocated_.size() && this->allocated_[index];
    }

  private:
    uint32_t next_ = 0;
    std::vector<uint32_t> free_slots_;
    std::vector<bool> allocated_;
  };

protected:
  // Reuses SamplerCreateInfo values across allocations. Implementations call
  // these helpers around their backend-specific descriptor writes.
  std::optional<uint32_t> cached_sampler(const vk::SamplerCreateInfo& info) const;
  void remember_sampler(const vk::SamplerCreateInfo& info, uint32_t index);

private:
  std::vector<std::pair<vk::SamplerCreateInfo, uint32_t>> sampler_cache_;
};

} // namespace hierro
