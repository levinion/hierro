#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hierro {

enum class SsrtDebugView : uint8_t {
  Composite = 0,
  SsrOnly = 1,
  SsgiOnly = 2,
};

struct SsrtSettings {
  bool enable_ssr = true;
  bool enable_ssgi = true;
  float ssr_intensity = 0.85f;
  float ssr_max_roughness = 0.65f;
  float ssgi_intensity = 0.65f;
  float max_distance = 25.f;
  float thickness = 0.35f;
  uint32_t max_steps = 28;
  float temporal_blend = 0.12f;
  SsrtDebugView debug_view = SsrtDebugView::Composite;
};

struct SsrtConfig {
  std::string input_color_name = "scene.main_color";
  std::string depth_input_name = "scene.main_depth";
  std::string normal_input_name = "scene.g_normal";
  std::string albedo_input_name = "scene.g_albedo";
  std::string output_color_name = "scene.main_color";
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path hiz_shader_path = "shaders/hierro_scene_hiz.spv";
  std::filesystem::path trace_shader_path = "shaders/hierro_scene_ssrt_trace.spv";
  std::filesystem::path denoise_shader_path = "shaders/hierro_scene_ssrt_denoise.spv";
  std::filesystem::path composite_shader_path = "shaders/hierro_scene_ssrt_composite.spv";
};

class SsrtPlugin final: public Plugin {
public:
  explicit SsrtPlugin(SsrtConfig config = {});
  ~SsrtPlugin() override;

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SsrtConfig config_;
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
