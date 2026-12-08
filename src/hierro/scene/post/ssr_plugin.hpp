#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>

namespace hierro {

struct SsrTraceSet {};

struct SsrFallbackSet {};

struct SsrResolveSet {};

struct ScreenSpaceReflections {
  bool enabled = true;

  bool operator==(const ScreenSpaceReflections&) const = default;
};

enum class SsrPreset : uint8_t { Off = 0, Performance = 1, Quality = 2 };

struct SsrSettings {
  SsrPreset preset = SsrPreset::Quality;
  bool enabled = false;
  float intensity = 1.0f;
  float max_roughness = 0.65f;
  float max_distance = 25.f;
  float thickness = 0.5f;
  uint32_t max_steps = 16;
  float temporal_blend = 0.12f;
  bool debug_only = false;
};

inline void apply_preset(SsrSettings& settings, SsrPreset preset) {
  settings.preset = preset;
  switch (preset) {
    case SsrPreset::Off:
      settings.enabled = false;
      break;
    case SsrPreset::Performance:
      settings.enabled = true;
      settings.max_steps = 8;
      settings.max_distance = 15.f;
      settings.intensity = 0.75f;
      settings.max_roughness = 0.45f;
      settings.temporal_blend = 0.2f;
      break;
    case SsrPreset::Quality:
      settings.enabled = true;
      settings.max_steps = 32;
      settings.max_distance = 40.f;
      settings.intensity = 1.2f;
      settings.max_roughness = 0.75f;
      settings.temporal_blend = 0.08f;
      break;
  }
}

struct SsrConfig {
  std::string input_color_name = std::string(graph_slots::kHdrColor);
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string normal_input_name = std::string(graph_slots::kGBufferNormal);
  std::string albedo_input_name = std::string(graph_slots::kGBufferAlbedo);
  std::string hiz_input_name = std::string(graph_slots::kHiZ0);
  std::string output_color_name = std::string(graph_slots::kHdrColor);
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path trace_shader_path = "shaders/hierro_scene_ssr_trace.spv";
  std::filesystem::path denoise_shader_path = "shaders/hierro_scene_ssr_denoise.spv";
  std::filesystem::path composite_shader_path = "shaders/hierro_scene_ssr_composite.spv";
};

class SsrPlugin final: public Plugin {
public:
  explicit SsrPlugin(SsrConfig config = {});
  ~SsrPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SsrConfig config_;
  struct State;
  std::unique_ptr<State> state_;
  std::unordered_map<uint32_t, ScreenSpaceReflections> synced_reflections_;
};

} // namespace hierro
