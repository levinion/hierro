#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <filesystem>
#include <string>

namespace hierro {

struct Skybox {
  bool enabled = true;
  bool sun_disk = true;
  float intensity = 1.0f;
  float sun_intensity = 1.0f;

  bool operator==(const Skybox&) const = default;
};

struct SkyboxConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_skybox.spv";
  std::string color_target_name = std::string(graph_slots::kHdrColor);
  std::string depth_target_name = std::string(graph_slots::kMainDepth);
};

class SkyboxPlugin final: public Plugin {
public:
  explicit SkyboxPlugin(SkyboxConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SkyboxConfig config_;
};

} // namespace hierro
