#pragma once

#include <vk_mem_alloc.h>
#include "hierro/renderer/alloc.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

struct Image {
  vk::Image image = nullptr;
  std::shared_ptr<Allocator> allocator = nullptr;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo* alloc_info = nullptr;

  static absl::StatusOr<std::unique_ptr<Image>> init(
    std::shared_ptr<Allocator> allocator,
    const VkImageCreateInfo* image_info
  );

  ~Image();
};

} // namespace hierro
