#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>

namespace hierro {

struct Bloom {
  bool enabled = true;
  float intensity = 0.04f;
  float threshold = 1.0f;

  bool operator==(const Bloom&) const = default;
};

enum class PostProcessPreset : uint8_t { Off = 0, Neutral = 1, Cinematic = 2 };

struct PostProcessSettings {
  PostProcessPreset preset = PostProcessPreset::Neutral;
  bool enabled = true;
  float exposure = 1.0f;
  bool bloom_enabled = false;
  bool enable_bloom = false;
  float bloom_threshold = 1.0f;
  float bloom_soft_knee = 0.5f;
  float bloom_intensity = 0.12f;
  float radial_blur_strength = 0.f;
  glm::vec2 radial_blur_center { 0.5f, 0.5f };
  float vignette_strength = 0.f;
  float vignette_softness = 0.45f;
  glm::vec3 vignette_color { 0.f, 0.f, 0.f };
};

inline void apply_preset(PostProcessSettings& settings, PostProcessPreset preset) {
  settings.preset = preset;
  switch (preset) {
    case PostProcessPreset::Off:
      settings.enabled = false;
      settings.bloom_enabled = false;
      settings.enable_bloom = false;
      settings.exposure = 1.f;
      settings.bloom_intensity = 0.f;
      settings.radial_blur_strength = 0.f;
      settings.vignette_strength = 0.f;
      break;
    case PostProcessPreset::Neutral:
      settings.enabled = true;
      settings.bloom_enabled = true;
      settings.enable_bloom = true;
      settings.exposure = 1.f;
      settings.bloom_threshold = 1.f;
      settings.bloom_soft_knee = 0.5f;
      settings.bloom_intensity = 0.08f;
      settings.radial_blur_strength = 0.f;
      settings.vignette_strength = 0.f;
      break;
    case PostProcessPreset::Cinematic:
      settings.enabled = true;
      settings.bloom_enabled = true;
      settings.enable_bloom = true;
      settings.exposure = 1.15f;
      settings.bloom_threshold = 0.8f;
      settings.bloom_soft_knee = 0.65f;
      settings.bloom_intensity = 0.22f;
      settings.radial_blur_strength = 0.f;
      settings.vignette_strength = 0.f;
      break;
  }
}

struct PostProcessConfig {
  bool enable_bloom = true;
  std::string input_color_name = std::string(graph_slots::kHdrColor);
  ImageId output_target = SWAPCHAIN_ID;
  std::string output_color_name = std::string(graph_slots::kPostOutput);
  std::filesystem::path bloom_shader_path = "shaders/hierro_scene_bloom.spv";
  std::filesystem::path tonemap_shader_path = "shaders/hierro_scene_tonemap.spv";
};

class PostProcessPlugin final: public Plugin {
public:
  explicit PostProcessPlugin(PostProcessConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  PostProcessConfig config_;
  std::unordered_map<uint32_t, Bloom> synced_bloom_;
};

} // namespace hierro
