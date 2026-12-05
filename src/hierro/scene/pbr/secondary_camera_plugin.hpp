#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/types.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace hierro {

struct SecondaryCameraTargetSpec {
  std::string image_name = "camera.pip";
  Extent2D extent { 384, 216 };
  Format format = Format::eR8G8B8A8Srgb;
  bool draw_skybox = true;
};

struct SecondaryCameraConfig {
  std::vector<SecondaryCameraTargetSpec> targets;
  std::filesystem::path mesh_shader_path = "shaders/hierro_scene_mesh.spv";
  std::filesystem::path skybox_shader_path = "shaders/hierro_scene_skybox.spv";
};

class SecondaryCameraPlugin final: public Plugin {
public:
  explicit SecondaryCameraPlugin(SecondaryCameraConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  SecondaryCameraConfig config_;
};

} // namespace hierro
