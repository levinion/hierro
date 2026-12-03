#pragma once

#include "hierro/core/plugin.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct CascadedShadowSettings {
  uint32_t cascade_count = 4;
  float split_lambda = 0.75f;
  float max_distance = 50.f;
  float cascade_blend = 0.1f;
  bool debug_cascades = false;
};

struct CascadedShadowConfig {
  uint32_t cascade_count = 4;
  uint32_t resolution = 2048;
  float split_lambda = 0.75f;
  float max_distance = 50.f;
  float cascade_blend = 0.1f;
  bool debug_cascades = false;
  std::filesystem::path shader_path = "shaders/hierro_scene_shadow.spv";
  std::string output_prefix = "scene.shadow_map";
};

class CascadedShadowPlugin final: public Plugin {
public:
  explicit CascadedShadowPlugin(CascadedShadowConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  CascadedShadowConfig config_;
};

} // namespace hierro
