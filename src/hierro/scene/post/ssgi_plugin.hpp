#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hierro {

struct SsgiTargets {
  ImageId raw {};
  PassId rt_fallback_pass {};
};

struct SsgiTraceSet {};

struct SsgiFallbackSet {};

struct SsgiResolveSet {};

struct ScreenSpaceGi {
  bool enabled = true;
  float intensity = 1.2f;
  float max_distance = 25.f;
  float thickness = 0.5f;
  uint32_t max_steps = 12;
  float temporal_blend = 0.12f;
  bool debug_only = false;

  bool operator==(const ScreenSpaceGi&) const = default;
};

struct SsgiConfig {
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path trace_shader_path = "shaders/hierro_scene_ssgi_trace.spv";
  std::filesystem::path svgf_temporal_shader_path = "shaders/hierro_scene_svgf_temporal.spv";
  std::filesystem::path svgf_atrous_shader_path = "shaders/hierro_scene_svgf_atrous.spv";
  std::filesystem::path composite_shader_path = "shaders/hierro_scene_ssgi_composite.spv";
};

class SsgiPlugin final: public Plugin {
public:
  explicit SsgiPlugin(SsgiConfig config = {});
  ~SsgiPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  SsgiConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
