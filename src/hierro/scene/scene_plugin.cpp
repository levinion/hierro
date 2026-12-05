#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/core/debug_panel.hpp"
#include <chrono>
#include <cstdio>
#include <utility>

namespace hierro {

MaterialHandle add_material(World& world, StandardMaterial material) {
  return world.ensure_resource<Assets<StandardMaterial>>().add(std::move(material));
}

hierro::StatusOr<MeshHandle> add_mesh(World& world, const MeshData& data) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("add_mesh requires RenderDevice");
  }
  return render->resources().upload_mesh(data);
}

entt::entity
spawn_mesh(World& world, Transform transform, MeshHandle mesh, MaterialHandle material) {
  return world.spawn(std::move(transform), MeshRenderer { mesh, material, true });
}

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
          loaded->root,
        };
      }
    );
  }
  app.add_system(Stage::PreUpdate, [](World& world) -> hierro::Status {
    auto view = world.registry().view<SceneRoot>();
    for (const auto entity : view) {
      auto& root = view.get<SceneRoot>(entity);
      if (root.state == SceneRootState::Pending) {
        if (root.path.empty()) {
          root.state = SceneRootState::Failed;
          root.error = "SceneRoot path is empty";
          std::fprintf(stderr, "[scene] failed to load scene root: %s\n", root.error.c_str());
          continue;
        }
        if (root.sync) {
          const auto prefix = "scene_root_" + std::to_string(static_cast<uint64_t>(entity));
          auto loaded = load_gltf(world, root.path, prefix);
          if (!loaded) {
            root.state = SceneRootState::Failed;
            root.error = loaded.error().message;
            std::fprintf(
              stderr,
              "[scene] failed to load %s: %s\n",
              root.path.string().c_str(),
              root.error.c_str()
            );
            continue;
          }
          world.set_parent(loaded->root, entity);
          root.instance_root = loaded->root;
          root.state = SceneRootState::Ready;
          std::fprintf(
            stderr,
            "[scene] %s: entities=%u meshes=%u textures=%u (sync)\n",
            root.path.filename().string().c_str(),
            static_cast<uint32_t>(loaded->entities.size()),
            static_cast<uint32_t>(loaded->meshes.size()),
            static_cast<uint32_t>(loaded->textures.size())
          );
          continue;
        }
        auto* server = world.try_resource<AssetServer>();
        if (!server) {
          const auto prefix = "scene_root_" + std::to_string(static_cast<uint64_t>(entity));
          auto loaded = load_gltf(world, root.path, prefix);
          if (!loaded) {
            root.state = SceneRootState::Failed;
            root.error = loaded.error().message;
            std::fprintf(
              stderr,
              "[scene] failed to load %s: %s\n",
              root.path.string().c_str(),
              root.error.c_str()
            );
            continue;
          }
          world.set_parent(loaded->root, entity);
          root.instance_root = loaded->root;
          root.state = SceneRootState::Ready;
          std::fprintf(
            stderr,
            "[scene] %s: entities=%u meshes=%u textures=%u (no AssetServer)\n",
            root.path.filename().string().c_str(),
            static_cast<uint32_t>(loaded->entities.size()),
            static_cast<uint32_t>(loaded->meshes.size()),
            static_cast<uint32_t>(loaded->textures.size())
          );
          continue;
        }
        root.handle = server->load<GltfScene>(world, root.path);
        if (!root.handle.valid()) {
          root.state = SceneRootState::Failed;
          root.error = "AssetServer could not start loading " + root.path.string();
          std::fprintf(
            stderr,
            "[scene] failed to load %s: %s\n",
            root.path.string().c_str(),
            root.error.c_str()
          );
          continue;
        }
        root.state = SceneRootState::Loading;
        continue;
      }
      if (root.state != SceneRootState::Loading) {
        continue;
      }
      auto* server = world.try_resource<AssetServer>();
      if (!server) {
        root.state = SceneRootState::Failed;
        root.error = "AssetServer disappeared while loading " + root.path.string();
        continue;
      }
      if (!root.handle.valid()) {
        root.state = SceneRootState::Failed;
        root.error = "SceneRoot has no valid asset handle";
        continue;
      }
      switch (server->load_state(root.handle)) {
        case LoadState::Loaded: {
          auto* scenes = world.try_resource<Assets<GltfScene>>();
          auto* scene = scenes ? scenes->get(root.handle) : nullptr;
          if (!scene || scene->root == entt::null) {
            root.state = SceneRootState::Failed;
            root.error = "AssetServer committed an empty glTF scene";
            break;
          }
          world.set_parent(scene->root, entity);
          root.instance_root = scene->root;
          root.state = SceneRootState::Ready;
          std::fprintf(
            stderr,
            "[scene] %s: entities=%u meshes=%u textures=%u load=%.1f ms\n",
            scene->path.filename().string().c_str(),
            scene->entity_count,
            scene->mesh_count,
            scene->texture_count,
            scene->elapsed_ms
          );
          break;
        }
        case LoadState::Failed:
          root.state = SceneRootState::Failed;
          root.error = server->last_error(root.handle);
          std::fprintf(
            stderr,
            "[scene] failed to load %s: %s\n",
            root.path.string().c_str(),
            root.error.c_str()
          );
          break;
        case LoadState::NotLoaded:
        case LoadState::Loading:
          break;
      }
    }
    return hierro::Ok();
  });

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
