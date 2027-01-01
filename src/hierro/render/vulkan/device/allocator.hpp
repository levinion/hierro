#pragma once

#include "hierro/core/base/status.hpp"
#include <vk_mem_alloc.h>
#include <vulkan/vulkan.hpp>
#include <memory>

namespace hierro {
class Device;
class Instance;

class Allocator {
public:
  Allocator() = default;

  static hierro::StatusOr<std::shared_ptr<Allocator>> init(Instance& instance, Device& device);

  ~Allocator() {
    vmaDestroyAllocator(this->allocator);
  };

  VmaAllocator allocator = nullptr;
};
} // namespace hierro
