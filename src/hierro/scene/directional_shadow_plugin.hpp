#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <filesystem>
#include <string>

namespace hierro {

struct DirectionalShadowConfig {
  uint32_t resolution = 2048;
  std::filesystem::path shader_path = "shaders/hierro_scene_shadow.spv";
  std::string output_name = "scene.shadow_map";
};

class DirectionalShadowPlugin final: public Plugin {
public:
  explicit DirectionalShadowPlugin(DirectionalShadowConfig config = {});

  std::string_view name() const override;
  std::optional<std::string_view> slot() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  DirectionalShadowConfig config_;
};

} // namespace hierro
