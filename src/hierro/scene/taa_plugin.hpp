#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct TaaSettings {
  bool enabled = true;
  float blend_factor = 0.1f;
};

struct TaaConfig {
  std::string input_color_name = "scene.main_color";
  std::string depth_input_name = "scene.main_depth";
  std::string output_color_name = "scene.main_color";
  Format color_format = Format::eR16G16B16A16F;
  std::filesystem::path shader_path = "shaders/hierro_scene_taa.spv";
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
};

} // namespace hierro
