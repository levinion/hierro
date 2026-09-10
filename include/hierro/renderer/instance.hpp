#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/status.hpp"

namespace hierro {

class Renderer;

class Instance {
public:
  Instance(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<Instance>> init(Renderer& renderer_);
  vk::raii::Instance instance = nullptr;
  // Non-null in Debug when VK_EXT_debug_utils is available.
  vk::raii::DebugUtilsMessengerEXT debug_messenger = nullptr;
  bool debug_utils_enabled = false;

private:
  vk::raii::Context context_;
  Renderer* renderer_;
};

} // namespace hierro
