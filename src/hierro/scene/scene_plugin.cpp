#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/core/debug_panel.hpp"
#include <chrono>
#include <utility>

namespace hierro {

std::string_view ScenePlugin::name() const {
  return "scene";
}

std::vector<PluginId> ScenePlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

std::vector<PluginId> ScenePlugin::after_plugins() const {
  return { plugin_id<TimePlugin>(), plugin_id<AssetPlugin>() };
}

namespace {
  struct GltfLoadJob {
    std::filesystem::path path;
    ParsedGltf parsed;
    float elapsed_ms = 0.f;
  };
} // namespace

hierro::Status ScenePlugin::build(App& app) {
  app.world().ensure_resource<Assets<StandardMaterial>>();
  app.world().ensure_resource<Assets<GltfScene>>();
  app.add_event<AssetEvent<GltfScene>>();
  if (auto* server = app.world().try_resource<AssetServer>(); server) {
    server->register_loader<GltfScene, GltfLoadJob>(
      { ".gltf", ".glb" },
      [](const std::filesystem::path& path) -> hierro::StatusOr<GltfLoadJob> {
        const auto started = std::chrono::steady_clock::now();
        auto parsed = parse_gltf_cpu(path);
        if (!parsed) {
          return std::unexpected(parsed.error());
        }
        const auto elapsed = std::chrono::steady_clock::now() - started;
        return GltfLoadJob {
          path,
          std::move(*parsed),
          std::chrono::duration<float>(elapsed).count() * 1000.f,
        };
      },
      [](World& world, GltfLoadJob&& job) -> hierro::StatusOr<GltfScene> {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::FailedPrecondition("ScenePlugin glTF commit requires RenderDevice");
        }
        auto loaded = commit_gltf(world, std::move(job.parsed));
        if (!loaded) {
          return std::unexpected(loaded.error());
        }
        return GltfScene {
          std::move(job.path),
          static_cast<uint32_t>(loaded->entities.size()),
          static_cast<uint32_t>(loaded->meshes.size()),
          static_cast<uint32_t>(loaded->textures.size()),
          job.elapsed_ms,
        };
      }
    );
  }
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
