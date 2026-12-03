#pragma once

#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <vector>

namespace hierro {

// Backend-neutral window/surface lifetime bridge. Render code only sees this
// interface; windowing code implements it without leaking Vulkan or platform window types.
class SurfaceProvider {
public:
  virtual ~SurfaceProvider() = default;

  virtual Extent2D extent() const = 0;
  virtual bool consume_resized() = 0;
  virtual bool is_minimized() const = 0;
  virtual StatusOr<std::vector<const char*>> vulkan_instance_extensions() const = 0;
  // instance is a VkInstance; out_surface receives a VkSurfaceKHR as an opaque
  // pointer-sized integer. Neither type appears in this header.
  virtual Status create_vulkan_surface(void* vk_instance, uint64_t* out_surface) const = 0;
};

} // namespace hierro
