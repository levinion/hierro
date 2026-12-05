#pragma once

#include "hierro/core/plugin.hpp"
#include <string_view>

namespace hierro {

class World;

void register_scene_debug_panels(World& world);

class ScenePlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
