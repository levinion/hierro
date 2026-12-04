#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/extract.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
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
  bool downscale_far_cascades = true;
  std::filesystem::path shader_path = "shaders/hierro_scene_shadow.spv";
  std::string output_prefix = "scene.shadow_map";
};

struct FrameShadowCascades {
  static constexpr uint32_t kMaxCascades = 4;
  uint32_t count = 0;
  std::array<glm::mat4, kMaxCascades> view_proj {};
  std::array<float, kMaxCascades> split_depths {};
  std::array<float, kMaxCascades> world_texel {};
  float blend = 0.1f;
  bool debug = false;
};

FrameShadowCascades compute_shadow_cascades(
  const FrameCamera& camera,
  const FrameLights& lights,
  const CascadedShadowSettings& settings,
  const std::array<float, FrameShadowCascades::kMaxCascades>& resolutions
);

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
