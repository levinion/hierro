#pragma once

#include "absl/status/statusor.h"
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>

namespace hierro {
class Renderer;
class Buffer;
class Image;

class Allocator {
public:
  Allocator(Renderer* renderer_) : renderer(renderer_) {}

  static absl::StatusOr<std::shared_ptr<Allocator>> init(Renderer* renderer);

  ~Allocator() {
    vmaDestroyAllocator(this->allocator);
  };

  VmaAllocator allocator = nullptr;

private:
  Renderer* renderer;
};
} // namespace hierro
