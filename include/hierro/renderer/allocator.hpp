#pragma once

#include "hierro/status.hpp"
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <memory>

namespace hierro {
class Renderer;
class Buffer;
class Image;

class Allocator {
public:
  Allocator() = default;

  static hierro::StatusOr<std::shared_ptr<Allocator>> init(Renderer& renderer_);

  ~Allocator() {
    vmaDestroyAllocator(this->allocator);
  };

  VmaAllocator allocator = nullptr;
};
} // namespace hierro
