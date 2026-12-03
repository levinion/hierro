#pragma once

#include <functional>
#include <memory>
#include <string_view>
#include <vector>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/vulkan/allocator.hpp"
#include "hierro/render/canvas.hpp"
#include "hierro/render/vulkan/device.hpp"
#include "hierro/render/vulkan/instance.hpp"
#include "hierro/core/status.hpp"

namespace hierro {

// Owns the low-level Vulkan object graph and the immediate-submit command
// pool. Everything above this layer depends on GpuContext, never on Renderer.
class GpuContext {
public:
  GpuContext() = default;
  ~GpuContext();

  static hierro::StatusOr<std::unique_ptr<GpuContext>> init(Canvas& canvas);

  bool has_surface() const;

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

  Canvas* canvas = nullptr; // borrowed
  std::unique_ptr<Instance> instance;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device;
  std::shared_ptr<Allocator> allocator;

private:
  hierro::Status create_single_time_pool();

  vk::raii::CommandPool single_time_pool_ = nullptr;
};

} // namespace hierro
