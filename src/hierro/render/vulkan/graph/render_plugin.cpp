#include "hierro/render/app/render_plugin.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include "hierro/render/app/mesh_asset.hpp"
#include "hierro/core/input/surface_provider.hpp"
#ifdef HIERRO_HAS_IPC
  #include "hierro/ipc/remote_plugin.hpp"
  #include "hierro/render/app/render_remote.hpp"
#endif
#include <utility>

namespace hierro {

RenderPlugin::RenderPlugin(RenderConfig config) : config_(std::move(config)) {}

std::string_view RenderPlugin::name() const {
  return "render";
}

std::vector<PluginId> RenderPlugin::after_plugins() const {
  return { plugin_id<AssetPlugin>() };
}

hierro::Status RenderPlugin::build(App& app) {
  app.add_event<SurfaceResized>();
  app.world().ensure_resource<RenderOutputs>();
  app.configure_set<render_startup_sets::Prepare>(Stage::Startup);
  app.configure_set<render_startup_sets::MainRenderer>(Stage::Startup)
    .after<render_startup_sets::Prepare>();
  app.configure_set<render_startup_sets::PostMain>(Stage::Startup)
    .after<render_startup_sets::MainRenderer>();
  app.configure_set<render_startup_sets::PostProcess>(Stage::Startup)
    .after<render_startup_sets::PostMain>();
  app.configure_set<render_startup_sets::Ui>(Stage::Startup)
    .after<render_startup_sets::PostProcess>();

  // External host mode: adopt a RenderDevice the host inserted before the
  // plugin built (for example one wired to its own native device).
  auto* existing = app.world().try_resource<RenderDevice>();
  if (!existing || !existing->renderer) {
    std::unique_ptr<Renderer> renderer;
    std::shared_ptr<SurfaceProvider> surface_provider;
    if (
      auto* provider = app.world().try_resource<std::shared_ptr<SurfaceProvider>>();
      provider && *provider
    ) {
      surface_provider = *provider;
    }
    if (surface_provider && !surface_provider->is_headless()) {
      HIERRO_ASSIGN_OR_RETURN(renderer, Renderer::init(surface_provider));
    } else {
      if (!surface_provider) {
        surface_provider = std::make_shared<HeadlessSurfaceProvider>(
          Extent2D { this->config_.width, this->config_.height },
          this->config_.headless_content_scale
        );
        app.insert_resource<std::shared_ptr<SurfaceProvider>>(surface_provider);
      }
      HIERRO_ASSIGN_OR_RETURN(
        renderer,
        Renderer::init_headless(surface_provider->extent(), this->config_.headless_format)
      );
    }
    app.insert_resource<RenderDevice>(RenderDevice { std::move(renderer) });
  }

  app.world().ensure_resource<Assets<TextureAsset>>();
  app.world().ensure_resource<Assets<MeshAsset>>();
  if (auto* server = app.world().try_resource<AssetServer>(); server) {
    register_texture_asset_loader(*server);
  }
  if (!this->config_.external_frame_driver) {
    app.add_system(Stage::Render, [](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      if (!render || !render->renderer) {
        return hierro::Ok();
      }
      return render->renderer->render_frame();
    });
  }
  app.add_system(Stage::Shutdown, [](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (render && render->renderer) {
      render->renderer->wait_idle();
    }
    return hierro::Ok();
  });
  app.add_system(Stage::Startup, [](World& world) -> hierro::Status {
#ifdef HIERRO_HAS_IPC
    if (auto* remote = world.try_resource<RemoteServer>()) {
      register_render_remote_methods(*remote);
    }
#else
    (void)world;
#endif
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
