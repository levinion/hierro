#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct SurfaceResized {
  uint32_t width = 0;
  uint32_t height = 0;
};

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

  virtual bool is_headless() const {
    return false;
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

class HeadlessSurfaceProvider final: public SurfaceProvider {
public:
  explicit HeadlessSurfaceProvider(
    Extent2D extent = Extent2D { 1280, 720 },
    float content_scale = 1.f
  ) :
    extent_(extent) {
    this->set_content_scale(content_scale);
  }

  Extent2D extent() const override {
    return this->extent_;
  }

  bool consume_resized() override {
    const bool resized = this->resized_;
    this->resized_ = false;
    return resized;
  }

  bool is_minimized() const override {
    return false;
  }

  bool is_headless() const override {
    return true;
  }

  std::string_view backend_name() const override {
    return "headless";
  }

  float content_scale() const override {
    return this->content_scale_;
  }

  void set_extent(Extent2D extent) {
    if (extent.width != this->extent_.width || extent.height != this->extent_.height) {
      this->extent_ = extent;
      this->resized_ = true;
    }
  }

  void set_content_scale(float content_scale) {
    if (!std::isfinite(content_scale)) {
      content_scale = 1.f;
    }
    this->content_scale_ = std::max(content_scale, 0.0001f);
  }

  StatusOr<std::vector<const char*>> vulkan_instance_extensions() const override {
    return std::vector<const char*> {};
  }

  Status create_vulkan_surface(void* vk_instance, uint64_t* out_surface) const override {
    (void)vk_instance;
    (void)out_surface;
    return Unsupported("headless surface provider has no native Vulkan surface");
  }

private:
  Extent2D extent_ { 1280, 720 };
  float content_scale_ = 1.f;
  bool resized_ = false;
};

} // namespace hierro
