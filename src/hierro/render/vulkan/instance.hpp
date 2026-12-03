#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/core/status.hpp"

namespace hierro {

class SurfaceProvider;

class Instance {
public:
  Instance() = default;

  static hierro::StatusOr<std::unique_ptr<Instance>> init(const SurfaceProvider* provider);

  vk::raii::Instance instance = nullptr;
  // Non-null in Debug when VK_EXT_debug_utils is available.
  vk::raii::DebugUtilsMessengerEXT debug_messenger = nullptr;
  bool debug_utils_enabled = false;

private:
  vk::raii::Context context_;
};

} // namespace hierro
