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

struct SsgiSettings {
  bool enabled = true;
  float intensity = 1.2f;
  float max_distance = 25.f;
  float thickness = 0.5f;
  uint32_t max_steps = 12;
  float temporal_blend = 0.12f;
  bool debug_only = false;
};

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
