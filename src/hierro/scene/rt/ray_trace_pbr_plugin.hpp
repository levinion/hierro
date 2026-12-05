#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hierro {

struct RayTracePbrConfig {
  std::string color_output_name = std::string(graph_slots::kHdrColor);
  Format hdr_format = Format::eR16G16B16A16F;
  std::filesystem::path hw_shader_path = "shaders/hierro_scene_raytrace_hw.spv";
  std::filesystem::path sw_shader_path = "shaders/hierro_scene_raytrace_sw.spv";
};

// Runtime counters surfaced to the debug overlay without exposing plugin
// internals.
struct RayTraceStats {
  RayTraceBackend active_backend = RayTraceBackend::Software;
  uint32_t accum_frames = 0;
  uint32_t instance_count = 0;
  uint32_t total_triangles = 0;
};

class RayTracePbrPlugin final: public Plugin {
public:
  explicit RayTracePbrPlugin(RayTracePbrConfig config = {});
  ~RayTracePbrPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  RayTracePbrConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
