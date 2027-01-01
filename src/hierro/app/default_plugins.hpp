#pragma once

#include "hierro/core/base/log.hpp"
#include "hierro/core/ecs/plugin_group.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/pbr/pbr_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#ifdef HIERRO_HAS_IPC
  #include "hierro/ipc/remote_plugin.hpp"
#endif
#include <string_view>

namespace hierro {

class DefaultPlugins final: public PluginGroup {
public:
  std::string_view name() const override {
    return "default_plugins";
  }

  // Enables windowless headless rendering without a SurfaceProvider.
  DefaultPlugins headless(Extent2D extent = Extent2D { 1280, 720 }) const;

#ifdef HIERRO_HAS_IPC
  // Explicitly enables and configures the remote IPC server.
  DefaultPlugins remote(RemoteConfig config = {}) const;
#endif

  PluginGroupBuilder build() const override;

private:
  bool headless_ = false;
  Extent2D headless_extent_ { 1280, 720 };
#ifdef HIERRO_HAS_IPC
  bool remote_explicit_ = false;
  RemoteConfig remote_config_ {};
#endif
};

} // namespace hierro
