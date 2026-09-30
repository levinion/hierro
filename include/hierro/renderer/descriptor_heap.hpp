#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <utility>
#include <vector>
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/texture.hpp"

namespace hierro {
class DescriptorHeap {
public:
  DescriptorHeap(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<DescriptorHeap>> init(Renderer& renderer_);

  void bind(vk::raii::CommandBuffer& command_buffer);

  TextureHandles alloc_texture(Texture& texture);
  uint32_t alloc_image(vk::ImageViewCreateInfo info);
  // Separate heap slot from alloc_image().
  uint32_t alloc_storage_image(vk::ImageViewCreateInfo info);
  uint32_t alloc_sampler(vk::SamplerCreateInfo info);
  hierro::Status update_image(uint32_t index, vk::ImageViewCreateInfo info);
  hierro::Status update_storage_image(uint32_t index, vk::ImageViewCreateInfo info);

  std::unique_ptr<Buffer> resource_heap_buffer;
  std::unique_ptr<Buffer> sampler_heap_buffer;

private:
  vk::PhysicalDeviceDescriptorHeapPropertiesEXT properties_;
  vk::DeviceSize resource_descriptor_limit_ =
    2048; // demo needs <10 descriptors; full 64K would waste ~4MB VRAM
  vk::DeviceSize sampler_descriptor_limit_ = 16;
  vk::DeviceSize resource_heap_offset_ = 0;
  vk::DeviceSize sampler_heap_offset_ = 0;
  vk::DeviceSize resource_heap_range_size_ = 0;
  vk::DeviceSize sampler_heap_range_size_ = 0;
  std::vector<std::pair<vk::SamplerCreateInfo, uint32_t>> sampler_cache_;

  uint32_t alloc_resource(vk::DescriptorType type, vk::ImageViewCreateInfo info);
  hierro::Status
  write_resource(uint32_t index, vk::DescriptorType type, vk::ImageViewCreateInfo info);
  hierro::Status write_sampler(uint32_t index, vk::SamplerCreateInfo info);

  uint32_t resource_index_ = 0;
  uint32_t sampler_index_ = 0;

  Renderer* renderer_;
};
} // namespace hierro
