#pragma once

#include <absl/status/statusor.h>
#include <vulkan/vulkan_raii.hpp>
#include <string>
#include <vector>
#include "hierro/types.hpp"

namespace hierro {
class Renderer;
}

namespace hierro {

struct PipelineDesc {
  std::string shader;
  std::vector<Format> color_formats;
  Format depth_format = Format::eUndefined;
  Samples samples = Samples::e1;
};

class Pipeline {
public:
  Pipeline(Renderer* renderer_) : renderer(renderer_) {}

  static absl::StatusOr<std::unique_ptr<Pipeline>> init(
    Renderer* renderer,
    const std::string& shader_path,
    const std::vector<Format>& color_formats,
    Format depth_format,
    Samples samples
  );

  static absl::StatusOr<std::unique_ptr<Pipeline>>
  create(Renderer* renderer, PipelineDesc desc);

  vk::raii::Pipeline pipeline = nullptr;

  Renderer* renderer;
};

} // namespace hierro
