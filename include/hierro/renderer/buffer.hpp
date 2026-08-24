#pragma once

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include "hierro/renderer/allocator.hpp"

namespace hierro {

class Buffer {
public:
  Buffer(Renderer* renderer);

  static absl::StatusOr<std::unique_ptr<Buffer>>
  init(Renderer* renderer, vk::BufferCreateInfo info);

  ~Buffer();

  void write(const void* data, size_t size);

  vk::DeviceAddress get_address();
  vk::DeviceSize get_size();
  uint8_t* get_mapped_data();

  vk::Buffer buffer = nullptr;

private:
  Renderer* renderer = nullptr;
  std::shared_ptr<Allocator> allocator;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo alloc_info;
};
} // namespace hierro
