#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene/extract.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

struct ShadowSetupSet {};

struct FrameShadowCascades {
  static constexpr uint32_t kMaxCascades = 4;
  uint32_t count = 0;
  std::array<glm::mat4, kMaxCascades> view_proj {};
  std::array<float, kMaxCascades> split_depths {};
  std::array<float, kMaxCascades> world_texel {};
  float blend = 0.1f;
  bool debug = false;
};

struct ShadowTargets {
  std::vector<ImageId> shadow_maps;
  std::vector<PassId> shadow_passes;
};

enum class ShadowPreset : uint8_t { Off = 0, Low = 1, Medium = 2, High = 3 };

struct CascadedShadowSettings {
  bool enabled = true;
  uint32_t cascade_count = 4;
  float split_lambda = 0.75f;
  float max_distance = 50.f;
  float cascade_blend = 0.1f;
  float bias = 0.0005f;
  bool debug_cascades = false;
};

inline void apply_preset(CascadedShadowSettings& settings, ShadowPreset preset) {
  switch (preset) {
    case ShadowPreset::Off:
      settings.enabled = false;
      settings.debug_cascades = false;
      break;
    case ShadowPreset::Low:
      settings.enabled = true;
      settings.cascade_count = 1;
      settings.max_distance = 30.f;
      settings.cascade_blend = 0.04f;
      settings.bias = 0.001f;
      settings.debug_cascades = false;
      break;
    case ShadowPreset::Medium:
      settings.enabled = true;
      settings.cascade_count = 2;
      settings.max_distance = 50.f;
      settings.cascade_blend = 0.1f;
      settings.bias = 0.0006f;
      settings.debug_cascades = false;
      break;
    case ShadowPreset::High:
      settings.enabled = true;
      settings.cascade_count = 4;
      settings.max_distance = 80.f;
      settings.cascade_blend = 0.15f;
      settings.bias = 0.0003f;
      settings.debug_cascades = false;
      break;
  }
}

struct CascadedShadowConfig {
  bool enabled = true;
  uint32_t cascade_count = 4;
  uint32_t resolution = 2048;
  float split_lambda = 0.75f;
  float max_distance = 50.f;
  float cascade_blend = 0.1f;
  float bias = 0.0005f;
  bool debug_cascades = false;
  bool downscale_far_cascades = true;
  std::filesystem::path shader_path = "shaders/hierro_scene_shadow.spv";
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
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  CascadedShadowConfig config_;
};

} // namespace hierro
