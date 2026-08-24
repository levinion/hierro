#pragma once

#include <absl/status/statusor.h>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/renderer.hpp"

namespace hierro {

class Pipeline {
public:
  Pipeline(Renderer* renderer) : renderer(renderer) {}

  static absl::StatusOr<std::unique_ptr<Pipeline>>
  init(Renderer* renderer, std::string shader_path);
  vk::raii::Pipeline pipeline = nullptr;
  Renderer* renderer;
};

} // namespace hierro
