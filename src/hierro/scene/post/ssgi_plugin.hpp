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

struct SsgiTraceSet {};

struct SsgiFallbackSet {};

struct SsgiResolveSet {};

struct ScreenSpaceGi {
  bool enabled = true;

  bool operator==(const ScreenSpaceGi&) const = default;
};

enum class SsgiPreset : uint8_t { Off = 0, Performance = 1, Quality = 2 };

struct SsgiSettings {
  SsgiPreset preset = SsgiPreset::Quality;
  bool enabled = false;
  float intensity = 1.2f;
  float max_distance = 25.f;
  float thickness = 0.5f;
  uint32_t max_steps = 12;
  float temporal_blend = 0.12f;
  bool debug_only = false;
};

inline void apply_preset(SsgiSettings& settings, SsgiPreset preset) {
  settings.preset = preset;
  switch (preset) {
    case SsgiPreset::Off:
      settings.enabled = false;
      break;
    case SsgiPreset::Performance:
      settings.enabled = true;
      settings.max_steps = 6;
      settings.max_distance = 15.f;
      settings.intensity = 0.8f;
      settings.temporal_blend = 0.2f;
      break;
    case SsgiPreset::Quality:
      settings.enabled = true;
      settings.max_steps = 24;
      settings.max_distance = 40.f;
      settings.intensity = 1.5f;
      settings.temporal_blend = 0.08f;
      break;
  }
}

struct SsgiConfig {
  std::string input_color_name = std::string(graph_slots::kHdrColor);
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string normal_input_name = std::string(graph_slots::kGBufferNormal);
  std::string albedo_input_name = std::string(graph_slots::kGBufferAlbedo);
  std::string hiz_input_name = std::string(graph_slots::kHiZ1);
  std::string output_color_name = std::string(graph_slots::kHdrColor);
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path trace_shader_path = "shaders/hierro_scene_ssgi_trace.spv";
  std::filesystem::path denoise_shader_path = "shaders/hierro_scene_ssgi_denoise.spv";
  std::filesystem::path composite_shader_path = "shaders/hierro_scene_ssgi_composite.spv";
};

class SsgiPlugin final: public Plugin {
public:
  explicit SsgiPlugin(SsgiConfig config = {});
  ~SsgiPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SsgiConfig config_;
  struct State;
  std::unique_ptr<State> state_;
  std::unordered_map<uint32_t, ScreenSpaceGi> synced_gi_;
};

} // namespace hierro
