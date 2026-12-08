#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>

namespace hierro {

struct TemporalAntiAliasing {
  bool enabled = true;
  float history_weight = 0.9f;
  float blend_factor = 0.1f;

  bool operator==(const TemporalAntiAliasing&) const = default;
};

struct TaaConfig {
  std::string input_color_name = std::string(graph_slots::kHdrColor);
  std::string depth_input_name = std::string(graph_slots::kMainDepth);
  std::string output_color_name = std::string(graph_slots::kHdrColor);
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path shader_path = "shaders/hierro_scene_taa.spv";
};

struct FrameTemporalCamera {
  glm::mat4 prev_view_proj_unjittered { 1.f };
  glm::vec2 jitter_ndc { 0.f };
  uint64_t frame_index = 0;
  bool history_valid = false;
};

class TaaPlugin final: public Plugin {
public:
  explicit TaaPlugin(TaaConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  TaaConfig config_;
  ImageId input_color_ = INVALID_IMAGE_ID;
  ImageId output_color_ = INVALID_IMAGE_ID;
  bool registered_ = false;
};

} // namespace hierro
