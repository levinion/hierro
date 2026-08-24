#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <absl/status/statusor.h>

namespace hierro {

class Renderer;

class Instance {
public:
  Instance(Renderer* renderer) : renderer(renderer) {}

  static absl::StatusOr<std::unique_ptr<Instance>> init(Renderer* renderer);
  vk::raii::Instance instance = nullptr;

private:
  vk::raii::Context context;
  Renderer* renderer;
};

} // namespace hierro
