#pragma once

#include <functional>
#include <string>
#include <memory>
#include <string_view>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/vulkan/device/allocator.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/device/instance.hpp"
#include "hierro/core/base/status.hpp"

namespace hierro {

// Owns the low-level Vulkan object graph and the immediate-submit command
// pool. Everything above this layer depends on GpuContext, never on Renderer.
struct GpuHeadlessDesc {
  Extent2D extent { 1, 1 };
  Format format = Format::eB8G8R8A8Unorm;
  std::vector<std::string> extra_instance_extensions {};
  std::vector<std::string> extra_device_extensions {};
  std::vector<std::string> optional_device_extensions {};
  std::function<bool(vk::PhysicalDevice)> physical_device_selector {};
};

class GpuContext {
public:
  GpuContext() = default;
  ~GpuContext();

  static hierro::StatusOr<std::unique_ptr<GpuContext>>
  init(std::shared_ptr<SurfaceProvider> provider);
  static hierro::StatusOr<std::unique_ptr<GpuContext>>
  init_headless(Extent2D extent, Format format = Format::eR8G8B8A8Srgb);
  static hierro::StatusOr<std::unique_ptr<GpuContext>> init_headless(const GpuHeadlessDesc& desc);

  bool has_surface() const;
  SampleCount clamp_sample_count(SampleCount requested) const;
  bool gpu_timings_supported() const;
  float timestamp_period_ns() const;

  bool is_headless() const {
    return !this->has_surface();
  }

  // Records and synchronously submits one command buffer. The single-time
  // pool is reset on every exit path.
  hierro::Status
  submit_immediate(const std::function<hierro::Status(vk::raii::CommandBuffer&)>& record);

  hierro::Status wait_for_fence(VkFence fence, std::string_view what) const;
  hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(const std::vector<char>& code) const;

  // Declared first so it is destroyed after the Vulkan surface and instance.
  std::shared_ptr<SurfaceProvider> surface_provider;
  Extent2D headless_extent { 800, 600 };
  Format headless_format = Format::eR8G8B8A8Srgb;
  std::unique_ptr<Instance> instance;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device;
  std::shared_ptr<Allocator> allocator;
  bool timestamps_supported_ = false;
  float timestamp_period_ns_ = 0.f;

private:
  hierro::Status create_single_time_pool();
  void init_timestamp_support();

  vk::raii::CommandPool single_time_pool_ = nullptr;
};

} // namespace hierro
