#pragma once

#include <vk_mem_alloc.h>
#include "hierro/renderer/alloc.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

struct Buffer {
  std::shared_ptr<Allocator> allocator;
  vk::Buffer buffer = nullptr;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo* alloc_info = nullptr;

  static absl::StatusOr<std::unique_ptr<Buffer>> init(
    std::shared_ptr<Allocator> allocator,
    const VkBufferCreateInfo* buffer_info
  );

  void write(const void* data, size_t size);

  ~Buffer();
};
} // namespace hierro
