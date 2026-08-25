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

  static absl::StatusOr<std::unique_ptr<Pipeline>> init(
    Renderer* renderer,
    std::string shader_path,
    std::vector<vk::Format> color_formats,
    vk::Format depth_format,
    bool has_vertex_input = true
  );

  static absl::StatusOr<std::unique_ptr<Pipeline>> init(
    Renderer* renderer,
    std::string shader_path,
    std::vector<vk::Format> color_formats,
    vk::Format depth_format,
    vk::SampleCountFlagBits samples,
    bool has_vertex_input
  );

  vk::raii::Pipeline pipeline = nullptr;

  Renderer* renderer;
};

} // namespace hierro
