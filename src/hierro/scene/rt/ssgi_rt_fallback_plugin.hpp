#pragma once

#include "hierro/core/plugin.hpp"
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace hierro {

struct SsgiRtFallbackSettings {
  bool enabled = true;
  bool trace_shadows = true;
  float max_distance = 40.f;
  uint32_t max_steps = 32;
  bool debug_mask = false;
};

struct SsgiRtFallbackConfig {
  std::filesystem::path sw_shader_path = "shaders/hierro_scene_ssgi_rt_fallback_sw.spv";
  std::filesystem::path hw_shader_path = "shaders/hierro_scene_ssgi_rt_fallback_hw.spv";
};

class SsgiRtFallbackPlugin final: public Plugin {
public:
  explicit SsgiRtFallbackPlugin(SsgiRtFallbackConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  SsgiRtFallbackConfig config_;
  bool shadow_default_applied_ = false;
};

} // namespace hierro
