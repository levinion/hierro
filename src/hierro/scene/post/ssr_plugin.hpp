#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hierro {

struct SsrTargets {
  ImageId raw {};
  PassId rt_fallback_pass {};
};

struct SsrTraceSet {};

struct SsrFallbackSet {};

struct SsrResolveSet {};

struct ScreenSpaceReflections {
  bool enabled = true;
  float intensity = 1.0f;
  float max_roughness = 0.45f;
  float max_distance = 25.f;
  float thickness = 0.5f;
  uint32_t max_steps = 16;
  float temporal_blend = 0.12f;
  bool debug_only = false;

  bool operator==(const ScreenSpaceReflections&) const = default;
};

struct SsrConfig {
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path trace_shader_path = "shaders/hierro_scene_ssr_trace.spv";
  std::filesystem::path svgf_temporal_shader_path = "shaders/hierro_scene_svgf_temporal.spv";
  std::filesystem::path svgf_atrous_shader_path = "shaders/hierro_scene_svgf_atrous.spv";
  std::filesystem::path composite_shader_path = "shaders/hierro_scene_ssr_composite.spv";
};

class SsrPlugin final: public Plugin {
public:
  explicit SsrPlugin(SsrConfig config = {});
  ~SsrPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  SsrConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
