#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/core/debug_panel.hpp"
#include <utility>

namespace hierro {

std::string_view ScenePlugin::name() const {
  return "scene";
}

std::vector<PluginId> ScenePlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

std::vector<PluginId> ScenePlugin::after_plugins() const {
  return { plugin_id<TimePlugin>() };
}

hierro::Status ScenePlugin::build(App& app) {
  app.world().ensure_resource<Assets<StandardMaterial>>();
  app.world().ensure_resource<Environment>();
  app.world().ensure_resource<FrameCamera>();
  app.world().ensure_resource<FrameLights>();
  app.world().ensure_resource<FrameDraws>();
  app.world().ensure_resource<VisibleDraws>();
  app.world().ensure_resource<FrameSecondaryCameras>();
  app.add_system(Stage::Startup, [](World& world) { register_scene_debug_panels(world); });

  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        if (auto* exits = world.try_resource<Events<AppExit>>(); exits && !exits->empty()) {
          return hierro::Ok();
        }
        const auto extent = render->get_renderer().get_extent();
        const float aspect = extent.height > 0 ? float(extent.width) / float(extent.height) : 1.f;
        return extract_scene(world.registry(), render->resources(), aspect);
      }
    )
    .named("scene_extract")
    .in_set<ExtractCoreSet>();
  return hierro::Ok();
}

} // namespace hierro
