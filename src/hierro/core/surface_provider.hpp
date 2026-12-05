#pragma once

#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct DisplayOutputInfo {
  uint32_t output_id = 0;
  std::string name;
  Extent2D extent {};
  uint32_t refresh_mhz = 60000;
  float content_scale = 1.f;
  bool primary = true;
};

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

  virtual std::string_view backend_name() const {
    return "unknown";
  }

  virtual float content_scale() const {
    return 1.f;
  }

  virtual std::vector<DisplayOutputInfo> outputs() const {
    return { DisplayOutputInfo {
      .output_id = 0,
      .name = "primary",
      .extent = this->extent(),
      .refresh_mhz = 60000,
      .content_scale = this->content_scale(),
      .primary = true,
    } };
  }

  // Hosts such as a display-plane compositor need the selected physical device
  // to create their platform surface. Instance-only hosts keep the default
  // false behaviour.
  virtual bool needs_physical_device_for_surface() const {
    return false;
  }

  virtual Status create_vulkan_surface_for_device(
    void* vk_instance,
    void* vk_physical_device,
    uint64_t* out_surface
  ) const {
    (void)vk_physical_device;
    return this->create_vulkan_surface(vk_instance, out_surface);
  }
};

} // namespace hierro
