#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/core/debug_panel.hpp"
#include <array>
#include <unordered_map>
#include <chrono>
#include <memory>
#include <cstdio>
#include <utility>

namespace hierro {
namespace detail {
  void hierro_embedded_shaders_hierro_scene();
}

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

struct ScenePlugin::State {
  struct Binding {
    MeshHandle mesh {};
    MaterialHandle material {};
  };

  struct MaterialRef {
    uint32_t count = 0;
    bool textures_retained = false;
    std::array<TextureHandle, 3> textures {};
  };

  explicit State(entt::registry& registry) :
    on_construct_(registry.on_construct<MeshRenderer>().connect<&State::on_construct>(*this)),
    on_update_(registry.on_update<MeshRenderer>().connect<&State::on_update>(*this)),
    on_destroy_(registry.on_destroy<MeshRenderer>().connect<&State::on_destroy>(*this)) {
    for (auto [entity, renderer] : registry.view<MeshRenderer>().each()) {
      this->bind(registry, entity, renderer);
    }
  }

  ~State() {
    this->disconnect();
  }

  State(const State&) = delete;
  State& operator=(const State&) = delete;
  State(State&&) = delete;
  State& operator=(State&&) = delete;

  void disconnect() {
    if (!this->connected_) {
      return;
    }
    this->on_construct_.release();
    this->on_update_.release();
    this->on_destroy_.release();
    this->connected_ = false;
  }

  ResourceManager* resources(entt::registry& registry) {
    auto* render = registry.ctx().find<RenderDevice>();
    return render ? &render->resources() : nullptr;
  }

  Assets<StandardMaterial>* materials(entt::registry& registry) {
    return registry.ctx().find<Assets<StandardMaterial>>();
  }

  void retain_material(entt::registry& registry, MaterialHandle handle) {
    if (!handle.valid()) {
      return;
    }
    auto [found, inserted] = this->material_refs.try_emplace(handle);
    auto& material = found->second;
    if (!material.textures_retained) {
      if (auto* resources = this->resources(registry); resources) {
        if (auto* assets = this->materials(registry); assets) {
          if (auto* source = assets->get(handle); source) {
            material.textures = {
              source->albedo_texture,
              source->metallic_roughness_texture,
              source->normal_texture,
            };
            for (const auto texture : material.textures) {
              resources->retain(texture);
            }
          }
        }
        material.textures_retained = true;
      }
    }
    ++material.count;
    (void)inserted;
  }

  void release_material(entt::registry& registry, MaterialHandle handle) {
    if (!handle.valid()) {
      return;
    }
    auto found = this->material_refs.find(handle);
    if (found == this->material_refs.end() || found->second.count == 0) {
      return;
    }
    if (--found->second.count > 0) {
      return;
    }
    if (found->second.textures_retained) {
      if (auto* resources = this->resources(registry); resources) {
        for (const auto texture : found->second.textures) {
          resources->release(texture);
        }
      }
    }
    this->material_refs.erase(found);
    if (auto* assets = this->materials(registry); assets) {
      assets->remove(handle);
    }
  }

  void bind(entt::registry& registry, entt::entity entity, const MeshRenderer& renderer) {
    auto& binding = this->bindings[entity];
    if (binding.mesh == renderer.mesh && binding.material == renderer.material) {
      return;
    }
    if (auto* resources = this->resources(registry); resources) {
      resources->retain(renderer.mesh);
      this->retain_material(registry, renderer.material);
      resources->release(binding.mesh);
      this->release_material(registry, binding.material);
    }
    binding = Binding { renderer.mesh, renderer.material };
  }

  void on_construct(entt::registry& registry, entt::entity entity) {
    if (const auto* renderer = registry.try_get<MeshRenderer>(entity); renderer) {
      this->bind(registry, entity, *renderer);
    }
  }

  void on_update(entt::registry& registry, entt::entity entity) {
    if (const auto* renderer = registry.try_get<MeshRenderer>(entity); renderer) {
      this->bind(registry, entity, *renderer);
    }
  }

  void on_destroy(entt::registry& registry, entt::entity entity) {
    auto found = this->bindings.find(entity);
    if (found == this->bindings.end()) {
      return;
    }
    if (auto* resources = this->resources(registry); resources) {
      resources->release(found->second.mesh);
      this->release_material(registry, found->second.material);
    }
    this->bindings.erase(found);
  }

  std::unordered_map<entt::entity, Binding> bindings;
  std::unordered_map<MaterialHandle, MaterialRef> material_refs;
  std::unordered_map<entt::entity, Handle<GltfScene>> pending_loads;
  entt::connection on_construct_;
  entt::connection on_update_;
  entt::connection on_destroy_;
  bool connected_ = true;
};

ScenePlugin::ScenePlugin() {
  detail::hierro_embedded_shaders_hierro_scene();
}

ScenePlugin::~ScenePlugin() = default;

hierro::Status ScenePlugin::build(App& app) {
  app.world().ensure_resource<Assets<StandardMaterial>>();
  app.world().ensure_resource<Assets<GltfScene>>();
  app.add_event<AssetEvent<GltfScene>>();
  if (!this->state_) {
    this->state_ = std::make_unique<State>(app.world().registry());
  }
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
  app.add_system(Stage::PreUpdate, [this](World& world) -> hierro::Status {
    auto& registry = world.registry();
    auto view = registry.view<SceneRoot>();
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
        if (this->state_) {
          this->state_->pending_loads[entity] = root.handle;
        }
        continue;
      }
      if (root.state != SceneRootState::Loading) {
        continue;
      }
      auto* server = world.try_resource<AssetServer>();
      if (!server) {
        root.state = SceneRootState::Failed;
        root.error = "AssetServer disappeared while loading " + root.path.string();
        if (this->state_) {
          this->state_->pending_loads.erase(entity);
        }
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
          // If the cached GltfScene root is already owned by another SceneRoot
          // or was despawned by an earlier instance, instantiate a fresh copy so
          // multiple SceneRoots sharing the same path never steal or corrupt each other.
          entt::entity instance_root = scene->root;
          const bool root_available =
            registry.valid(instance_root) && !registry.all_of<Parent>(instance_root);
          if (!root_available) {
            const auto prefix = "scene_root_" + std::to_string(static_cast<uint64_t>(entity));
            auto loaded = load_gltf(world, root.path, prefix);
            if (!loaded) {
              root.state = SceneRootState::Failed;
              root.error = loaded.error().message;
              if (this->state_) {
                this->state_->pending_loads.erase(entity);
              }
              std::fprintf(
                stderr,
                "[scene] failed to instantiate %s: %s\n",
                root.path.string().c_str(),
                root.error.c_str()
              );
              break;
            }
            instance_root = loaded->root;
          }
          world.set_parent(instance_root, entity);
          root.instance_root = instance_root;
          root.state = SceneRootState::Ready;
          if (this->state_) {
            this->state_->pending_loads.erase(entity);
          }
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
          if (this->state_) {
            this->state_->pending_loads.erase(entity);
          }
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
    if (this->state_ && !this->state_->pending_loads.empty()) {
      auto* server = world.try_resource<AssetServer>();
      auto* scenes = world.try_resource<Assets<GltfScene>>();
      auto& pending = this->state_->pending_loads;
      for (auto it = pending.begin(); it != pending.end();) {
        const auto entity = it->first;
        const auto* root = registry.valid(entity) ? registry.try_get<SceneRoot>(entity) : nullptr;
        if (root && root->state != SceneRootState::Ready && root->state != SceneRootState::Failed) {
          ++it;
          continue;
        }
        if (root) {
          it = pending.erase(it);
          continue;
        }
        if (!server) {
          it = pending.erase(it);
          continue;
        }
        const auto state = server->load_state(it->second);
        if (state == LoadState::Loaded) {
          auto* scene = scenes ? scenes->get(it->second) : nullptr;
          if (scene && scene->root != entt::null && registry.valid(scene->root)) {
            const auto* parent = registry.try_get<Parent>(scene->root);
            const bool owned_by_live_scene = parent && registry.valid(parent->entity)
              && registry.all_of<SceneRoot>(parent->entity);
            if (!owned_by_live_scene) {
              world.despawn_recursive(scene->root);
            }
          }
          it = pending.erase(it);
        } else if (state == LoadState::Failed || state == LoadState::NotLoaded) {
          it = pending.erase(it);
        } else {
          ++it;
        }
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

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Camera & Environment",
      100,
      false,
      [](World& w, DebugUi& ui) {
        if (const auto* camera = w.try_resource<FrameCamera>(); camera) {
          ui.text(
            "Position: " + std::to_string(camera->camera_pos.x) + ", "
            + std::to_string(camera->camera_pos.y) + ", " + std::to_string(camera->camera_pos.z)
          );
          ui.text("FOV: " + std::to_string(camera->fov_y_deg));
        }
        if (auto* environment = w.try_resource<Environment>(); environment) {
          ui.slider_float("IBL intensity", environment->ibl_intensity, 0.f, 2.f);
        }
        auto sun_view = w.registry().view<DirectionalLight>();
        if (!sun_view.empty()) {
          auto& sun = sun_view.get<DirectionalLight>(*sun_view.begin());
          ui.slider_float("Sun intensity", sun.intensity, 0.f, 10.f);
          ui.slider_float("Sun red", sun.color.x, 0.f, 1.f);
          ui.slider_float("Sun green", sun.color.y, 0.f, 1.f);
          ui.slider_float("Sun blue", sun.color.z, 0.f, 1.f);
          ui.checkbox("Sun casts shadows", sun.cast_shadows);
        }
      }
    );
  });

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
