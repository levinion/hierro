#pragma once

#include "hierro/status.hpp"
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include "hierro/types.hpp"

namespace hierro {
class DescriptorBackend;
class GpuContext;
class Renderer;
} // namespace hierro

namespace hierro {

enum class CullMode : uint8_t {
  eNone,
  eBack,
  eFront,
};

enum class FrontFace : uint8_t {
  eCounterClockwise,
  eClockwise,
};

enum class PolygonMode : uint8_t {
  eFill,
  eLine,
};

enum class CompareOp : uint8_t {
  eLess,
  eLessOrEqual,
  eGreater,
  eGreaterOrEqual,
  eAlways,
};

enum class BlendMode : uint8_t {
  eNone,
  eAlpha,
  eAdditive,
};

// Engine-facing graphics state. Defaults mirror the historical hardcoded pipeline.
struct GraphicsPipelineState {
  CullMode cull_mode = CullMode::eNone;
  FrontFace front_face = FrontFace::eCounterClockwise;
  PolygonMode polygon_mode = PolygonMode::eFill;
  CompareOp depth_compare = CompareOp::eLess;
  bool depth_test = true; // Only applies when depth_format != eUndefined.
  bool depth_write = true; // Only applies when depth_format != eUndefined.
  BlendMode blend = BlendMode::eNone;
  std::string vertex_entry = "vertMain";
  std::string fragment_entry = "fragMain";
};

// Compute pipelines ignore color/depth/graphics state.
struct PipelineDesc {
  std::filesystem::path shader;
  std::vector<Format> color_formats;
  Format depth_format = Format::eUndefined;
  bool compute = false;
  GraphicsPipelineState graphics;
  std::string compute_entry = "compMain";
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
