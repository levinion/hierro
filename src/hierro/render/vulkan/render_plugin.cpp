#include "hierro/render/render_plugin.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/render/texture_asset.hpp"
#include "hierro/render/mesh_asset.hpp"
#include "hierro/core/surface_provider.hpp"
#include <utility>

namespace hierro {

class WindowPlugin;

RenderPlugin::RenderPlugin(RenderConfig config) : config_(std::move(config)) {}

std::string_view RenderPlugin::name() const {
  return "render";
}

std::vector<PluginId> RenderPlugin::after_plugins() const {
  return { plugin_id<AssetPlugin>(), plugin_id<WindowPlugin>() };
}

hierro::Status RenderPlugin::build(App& app) {
  app.world().ensure_resource<RenderOutputs>();
  app.configure_set<render_startup_sets::Prepare>(Stage::Startup);
  app.configure_set<render_startup_sets::MainRenderer>(Stage::Startup)
    .after<render_startup_sets::Prepare>();
  app.configure_set<render_startup_sets::PostMain>(Stage::Startup)
    .after<render_startup_sets::MainRenderer>();
  app.configure_set<render_startup_sets::ScreenSpace>(Stage::Startup)
    .after<render_startup_sets::PostMain>();
  app.configure_set<render_startup_sets::Transparent>(Stage::Startup)
    .after<render_startup_sets::ScreenSpace>();
  app.configure_set<render_startup_sets::AntiAliasing>(Stage::Startup)
    .after<render_startup_sets::Transparent>();
  app.configure_set<render_startup_sets::Effects>(Stage::Startup)
    .after<render_startup_sets::AntiAliasing>();
  app.configure_set<render_startup_sets::PostProcess>(Stage::Startup)
    .after<render_startup_sets::Effects>();
  app.configure_set<render_startup_sets::Ui>(Stage::Startup)
    .after<render_startup_sets::PostProcess>();

  // External host mode: adopt a RenderDevice the host inserted before the
  // plugin built (for example one wired to its own native device).
  auto* existing = app.world().try_resource<RenderDevice>();
  if (!existing || !existing->renderer) {
    std::unique_ptr<Renderer> renderer;
    auto* provider = app.world().try_resource<std::shared_ptr<SurfaceProvider>>();
    if (provider && *provider) {
      HIERRO_ASSIGN_OR_RETURN(renderer, Renderer::init(*provider));
    } else {
      HIERRO_ASSIGN_OR_RETURN(
        renderer,
        Renderer::init_headless(
          Extent2D { this->config_.width, this->config_.height },
          this->config_.headless_format
        )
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
  return hierro::Ok();
}

} // namespace hierro
