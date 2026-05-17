#pragma once

#include "absl/status/statusor.h"
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

namespace hierro {
class Renderer;

struct Allocator {
  VmaAllocator allocator = nullptr;
  static absl::StatusOr<std::shared_ptr<Allocator>> init(Renderer* renderer);
  void destroy(vk::Buffer buffer, VmaAllocation allocation);
  void destroy(vk::Image image, VmaAllocation allocation);

  ~Allocator() {
    vmaDestroyAllocator(this->allocator);
  };
};
} // namespace hierro
