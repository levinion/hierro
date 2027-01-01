#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/core/base/status.hpp"
#include <span>
#include <string>
#include <vector>

namespace hierro {

class SurfaceProvider;

class Instance {
public:
  Instance() = default;

  static hierro::StatusOr<std::unique_ptr<Instance>> init(
    const SurfaceProvider* provider,
    std::span<const std::string> extra_instance_extensions = {}
  );

  vk::raii::Instance instance = nullptr;
  // Non-null in Debug when VK_EXT_debug_utils is available.
  vk::raii::DebugUtilsMessengerEXT debug_messenger = nullptr;
  bool debug_utils_enabled = false;

private:
  vk::raii::Context context_;
};

} // namespace hierro
