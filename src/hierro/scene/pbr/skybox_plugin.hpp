#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/scene/components.hpp"
#include <filesystem>
#include <string>

namespace hierro {

struct SkyboxConfig {
  std::filesystem::path shader_path = "shaders/hierro_scene_skybox.spv";
};

class SkyboxPlugin final: public Plugin {
public:
  explicit SkyboxPlugin(SkyboxConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  SkyboxConfig config_;
};

} // namespace hierro
