#pragma once

#include "hierro/core/log.hpp"
#include "hierro/core/plugin_group.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/pbr_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#include <string_view>

namespace hierro {

class DefaultPlugins final: public PluginGroup {
public:
  std::string_view name() const override {
    return "default_plugins";
  }

  PluginGroupBuilder build() const override;
};

} // namespace hierro
