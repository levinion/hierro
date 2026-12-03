#pragma once

#include "hierro/status.hpp"
#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <vector>
#include "hierro/types.hpp"

namespace hierro {
class DescriptorBackend;
class GpuContext;
class Renderer;
} // namespace hierro

namespace hierro {

// Compute pipelines ignore color/depth formats.
struct PipelineDesc {
  std::filesystem::path shader;
  std::vector<Format> color_formats;
  Format depth_format = Format::eUndefined;
  bool compute = false;
};

class Pipeline {
public:
  Pipeline() = default;

  static hierro::StatusOr<std::unique_ptr<Pipeline>> create(
    GpuContext& gpu,
    DescriptorBackend& descriptors,
    PipelineDesc desc,
    vk::Format fallback_color_format
  );
  static hierro::StatusOr<std::unique_ptr<Pipeline>> create(Renderer& renderer, PipelineDesc desc);

  vk::raii::Pipeline pipeline = nullptr;
  bool is_compute = false;
};

} // namespace hierro
