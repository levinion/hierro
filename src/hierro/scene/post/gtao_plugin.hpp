#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace hierro {

struct AmbientOcclusion {
  bool enabled = true;
  float radius = 0.65f;
  float intensity = 1.0f;
  float power = 1.25f;
  float falloff = 0.75f;
  uint32_t slice_count = 3;
  uint32_t steps_per_slice = 4;
  bool bilateral_blur = true;
  bool multi_bounce = true;
  bool debug_view = false;

  bool operator==(const AmbientOcclusion&) const = default;
};

struct GtaoSettings {
  bool enabled = false;
  float radius = 0.65f;
  float intensity = 1.0f;
  float power = 1.25f;
  float falloff = 0.75f;
  uint32_t slice_count = 3;
  uint32_t steps_per_slice = 4;
  bool bilateral_blur = true;
  bool multi_bounce = true;
  bool debug_view = false;
};

struct GtaoConfig {
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string normal_input_name = std::string(graph_slots::kGBufferNormal);
  std::string raw_output_name = std::string(graph_slots::kAoRaw);
  std::string filtered_output_name = std::string(graph_slots::kAoFiltered);
  Format ao_format = Format::eR8Unorm;
  std::filesystem::path shader_path = "shaders/hierro_scene_gtao.spv";
  std::filesystem::path blur_shader_path = "shaders/hierro_scene_gtao_blur.spv";
};

class GtaoPlugin final: public Plugin {
public:
  explicit GtaoPlugin(GtaoConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  GtaoConfig config_;
  uint64_t frame_index_ = 0;
  std::unordered_map<uint32_t, AmbientOcclusion> synced_ao_;
};

} // namespace hierro
