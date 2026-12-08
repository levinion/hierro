#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace hierro {

struct ScreenSpaceShadows {
  bool enabled = true;
  float max_distance = 4.0f;
  uint32_t max_steps = 32;
  float thickness = 0.15f;
  float normal_bias = 0.015f;
  float intensity = 1.0f;
  float edge_fade = 0.08f;
  bool debug_view = false;

  bool operator==(const ScreenSpaceShadows&) const = default;
};

struct SssSettings {
  bool enabled = false;
  float max_distance = 4.0f;
  uint32_t max_steps = 32;
  float thickness = 0.15f;
  float normal_bias = 0.015f;
  float intensity = 1.0f;
  float edge_fade = 0.08f;
  bool debug_view = false;
};

struct SssConfig {
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string normal_input_name = std::string(graph_slots::kGBufferNormal);
  std::string output_name = std::string(graph_slots::kScreenSpaceShadow);
  Format shadow_format = Format::eR8Unorm;
  std::filesystem::path shader_path = "shaders/hierro_scene_sss.spv";
};

class ScreenSpaceShadowsPlugin final: public Plugin {
public:
  explicit ScreenSpaceShadowsPlugin(SssConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SssConfig config_;
  uint64_t frame_index_ = 0;
  std::unordered_map<uint32_t, ScreenSpaceShadows> synced_shadows_;
};

} // namespace hierro
