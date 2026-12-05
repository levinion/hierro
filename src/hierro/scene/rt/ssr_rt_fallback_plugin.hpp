#pragma once

#include "hierro/core/plugin.hpp"
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace hierro {

struct SsrRtFallbackSettings {
  bool enabled = true;
  bool trace_shadows = true;
  float max_distance = 50.f;
  uint32_t max_steps = 32;
  bool debug_mask = false;
};

struct SsrRtFallbackConfig {
  std::filesystem::path sw_shader_path = "shaders/hierro_scene_ssr_rt_fallback_sw.spv";
  std::filesystem::path hw_shader_path = "shaders/hierro_scene_ssr_rt_fallback_hw.spv";
};

class SsrRtFallbackPlugin final: public Plugin {
public:
  explicit SsrRtFallbackPlugin(SsrRtFallbackConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  SsrRtFallbackConfig config_;
  bool shadow_default_applied_ = false;
};

} // namespace hierro
