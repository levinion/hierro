#pragma once

#include "hierro/core/log.hpp"
#include "hierro/core/plugin_group.hpp"
#include "hierro/core/types.hpp"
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

  // Enables windowless headless rendering without a SurfaceProvider.
  DefaultPlugins headless(Extent2D extent = Extent2D { 1280, 720 }) const;

  PluginGroupBuilder build() const override;

private:
  bool headless_ = false;
  Extent2D headless_extent_ { 1280, 720 };
};

} // namespace hierro
