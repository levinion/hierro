#pragma once

#include "hierro/core/base/status.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>
#include "hierro/core/base/types.hpp"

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

enum class PrimitiveTopology : uint8_t {
  eTriangleList = 0,
  eLineList = 1,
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
  ePremultipliedAlpha,
};

// Engine-facing graphics state. Defaults mirror the historical hardcoded pipeline.
struct GraphicsPipelineState {
  CullMode cull_mode = CullMode::eNone;
  FrontFace front_face = FrontFace::eCounterClockwise;
  PolygonMode polygon_mode = PolygonMode::eFill;
  PrimitiveTopology topology = PrimitiveTopology::eTriangleList;
  CompareOp depth_compare = CompareOp::eLess;
  bool depth_test = true; // Only applies when depth_format != eUndefined.
  bool depth_write = true; // Only applies when depth_format != eUndefined.
  bool depth_bias = false;
  float depth_bias_constant = 0.f;
  float depth_bias_slope = 0.f;
  BlendMode blend = BlendMode::eNone;
  SampleCount samples = SampleCount::e1;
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
  ~Pipeline();
  Pipeline(const Pipeline&) = delete;
  Pipeline& operator=(const Pipeline&) = delete;
  Pipeline(Pipeline&&) noexcept;
  Pipeline& operator=(Pipeline&&) noexcept;

  struct Impl;

private:
  friend struct PipelineInternal;
  Pipeline();
  explicit Pipeline(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
