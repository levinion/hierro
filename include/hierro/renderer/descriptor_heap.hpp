#pragma once

#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/texture.hpp"

namespace hierro {
class DescriptorHeap {
public:
  DescriptorHeap(Renderer* renderer_) : renderer(renderer_) {}

  static absl::StatusOr<std::unique_ptr<DescriptorHeap>>
  init(Renderer* renderer);

  void bind(vk::raii::CommandBuffer& command_buffer);

  TextureHandles alloc_texture(Texture& texture);
  uint32_t alloc_image(vk::ImageViewCreateInfo info);
  uint32_t alloc_sampler(vk::SamplerCreateInfo info);

  std::unique_ptr<Buffer> resource_heap_buffer;
  std::unique_ptr<Buffer> sampler_heap_buffer;

private:
  vk::PhysicalDeviceDescriptorHeapPropertiesEXT properties;
  vk::DeviceSize resource_descriptor_limit =
    2048; // demo needs <10 descriptors; full 64K would waste ~4MB VRAM
  vk::DeviceSize sampler_descriptor_limit = 16;

  uint32_t resource_index = 0;
  uint32_t sampler_index = 0;

  Renderer* renderer;
};
} // namespace hierro
