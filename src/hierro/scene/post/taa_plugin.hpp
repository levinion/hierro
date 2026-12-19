#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include "hierro/render/resource_id.hpp"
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
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  TaaConfig config_;
  ImageId input_color_ = ImageId{};
  ImageId active_input_ = ImageId{};
  ImageId output_color_ = ImageId{};
  PassId resolve_pass_ = PassId{};
  PassId copy_history_pass_ = PassId{};
  bool registered_ = false;
};

} // namespace hierro
