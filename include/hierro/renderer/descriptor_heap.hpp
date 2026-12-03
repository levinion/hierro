#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <utility>
#include <vector>
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/image.hpp"
#include "hierro/renderer/texture.hpp"

namespace hierro {
class DescriptorHeap {
public:
  DescriptorHeap(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<DescriptorHeap>> init(Renderer& renderer_);

  // Bindless mode: binds set 0 for the given bind point.
  // Heap mode: binds both heaps once; bind_point is ignored.
  void bind(vk::raii::CommandBuffer& command_buffer, vk::PipelineBindPoint bind_point);

  // nullptr in descriptor-heap mode; shared set-0 layout in bindless mode.
  vk::PipelineLayout pipeline_layout() const;

  TextureHandles alloc_texture(Texture& texture);
  uint32_t alloc_image(const Image& image);
  // Separate slot from alloc_image().
  uint32_t alloc_storage_image(const Image& image);
  uint32_t alloc_sampler(vk::SamplerCreateInfo info);
  hierro::Status update_image(uint32_t index, const Image& image);
  hierro::Status update_storage_image(uint32_t index, const Image& image);

  std::unique_ptr<Buffer> resource_heap_buffer;
  std::unique_ptr<Buffer> sampler_heap_buffer;

private:
  hierro::Status init_bindless();

  // Descriptor-heap state (VK_EXT_descriptor_heap).
  vk::PhysicalDeviceDescriptorHeapPropertiesEXT properties_;
  vk::DeviceSize resource_descriptor_limit_ =
    2048; // demo needs <10 descriptors; full 64K would waste ~4MB VRAM
  vk::DeviceSize sampler_descriptor_limit_ = 16;
  vk::DeviceSize resource_heap_offset_ = 0;
  vk::DeviceSize sampler_heap_offset_ = 0;
  vk::DeviceSize resource_heap_range_size_ = 0;
  vk::DeviceSize sampler_heap_range_size_ = 0;

  // Declared first so samplers outlive descriptor sets/pools during teardown.
  std::vector<vk::raii::Sampler> owned_samplers_;

  // Bindless-set state (binding 0 sampled, 1 storage, 2 sampler).
  vk::raii::DescriptorSetLayout bindless_set_layout_ = nullptr;
  vk::raii::DescriptorPool bindless_pool_ = nullptr;
  vk::raii::DescriptorSet bindless_set_ = nullptr;
  vk::raii::PipelineLayout bindless_pipeline_layout_ = nullptr;

  std::vector<std::pair<vk::SamplerCreateInfo, uint32_t>> sampler_cache_;

  uint32_t alloc_resource(vk::DescriptorType type, const Image& image);
  hierro::Status write_resource(uint32_t index, vk::DescriptorType type, const Image& image);
  hierro::Status write_sampler(uint32_t index, vk::SamplerCreateInfo info);

  uint32_t resource_index_ = 0;
  uint32_t sampler_index_ = 0;

  Renderer* renderer_;
};
} // namespace hierro
