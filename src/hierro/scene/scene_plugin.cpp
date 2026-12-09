#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/log.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/environment_map.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/core/debug_panel.hpp"
#include <algorithm>
#include <array>
#include <unordered_map>
#include <chrono>
#include <memory>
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

  void retain_material(MaterialHandle handle) {
    if (!handle.valid()) {
      return;
    }
    ++this->material_refs[handle].count;
  }

  bool material_pinned(entt::registry& registry, MaterialHandle handle) const {
    const auto* assets = registry.ctx().find<Assets<GltfAsset>>();
    if (!assets) {
      return false;
    }
    bool pinned = false;
    assets->each([&](Handle<GltfAsset>, const GltfAsset& asset) {
      if (pinned) {
        return;
      }
      pinned =
        std::find(asset.materials.begin(), asset.materials.end(), handle) != asset.materials.end();
    });
    return pinned;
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
    const bool pinned = this->material_pinned(registry, handle);
    this->material_refs.erase(found);
    // A cached glTF blueprint still owns this material even when the last
    // SceneRoot instance is destroyed. TextureAsset entries own the GPU
    // texture references, so material teardown never leaves a dangling handle.
    if (!pinned) {
      if (auto* assets = this->materials(registry); assets) {
        assets->remove(handle);
      }
    }
  }

  void bind(entt::registry& registry, entt::entity entity, const MeshRenderer& renderer) {
    auto& binding = this->bindings[entity];
    if (binding.mesh == renderer.mesh && binding.material == renderer.material) {
      return;
    }
    if (auto* resources = this->resources(registry); resources) {
      resources->retain(renderer.mesh);
      this->retain_material(renderer.material);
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
  std::unordered_map<entt::entity, Handle<GltfAsset>> pending_loads;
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
  auto& world = app.world();
  world.register_required<MeshRenderer, Transform>();
  world.register_required<MeshRenderer, Visibility>();
  world.register_required<Camera, Transform>();
  world.register_required<PointLight, Transform>();
  world.register_required<SpotLight, Transform>();
  world.register_required<SceneRoot, Transform>();

  app.world().ensure_resource<Assets<StandardMaterial>>();
  app.world().ensure_resource<Assets<GltfAsset>>();
  app.world().ensure_resource<Assets<EnvironmentMapAsset>>();
  app.add_event<AssetEvent<GltfAsset>>();
  app.add_event<AssetEvent<EnvironmentMapAsset>>();
  if (!this->state_) {
    this->state_ = std::make_unique<State>(app.world().registry());
  }
  if (auto* server = app.world().try_resource<AssetServer>(); server) {
    server->register_loader<EnvironmentMapAsset, EnvironmentMapCpuData>(
      { ".hdr" },
      [](const std::filesystem::path& path) -> hierro::StatusOr<EnvironmentMapCpuData> {
        return load_environment_map_cpu(path);
      },
      [](World& world, EnvironmentMapCpuData&& data, Handle<EnvironmentMapAsset> handle)
        -> hierro::StatusOr<EnvironmentMapAsset> {
        return commit_environment_map(world, std::move(data), handle);
      }
    );
    server->register_loader<GltfAsset, GltfLoadJob>(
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
      [](World& world, GltfLoadJob&& job) -> hierro::StatusOr<GltfAsset> {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::FailedPrecondition("ScenePlugin glTF commit requires RenderDevice");
        }
        auto asset = build_gltf_asset(world, std::move(job.parsed), "", true);
        if (!asset) {
          return std::unexpected(asset.error());
        }
        asset->path = job.path;
        asset->elapsed_ms = job.elapsed_ms;
        return std::move(*asset);
      }
    );
  }

  const auto instantiate_from_handle =
    [this](World& world, entt::entity entity, SceneRoot& root, Handle<GltfAsset> handle) -> bool {
    auto* assets = world.try_resource<Assets<GltfAsset>>();
    const auto* asset = assets ? assets->get(handle) : nullptr;
    if (!asset) {
      root.state = SceneRootState::Failed;
      root.error = "cached glTF blueprint is not available";
      if (this->state_) {
        this->state_->pending_loads.erase(entity);
      }
      hierro::log::error("scene", "failed to instantiate {}: {}", root.path.string(), root.error);
      return false;
    }
    auto instance = instantiate_gltf(
      world,
      *asset,
      entity,
      root.spawn_lights,
      root.spawn_cameras,
      root.activate_cameras
    );
    if (!instance) {
      root.state = SceneRootState::Failed;
      root.error = instance.error().message;
      if (this->state_) {
        this->state_->pending_loads.erase(entity);
      }
      hierro::log::error("scene", "failed to instantiate {}: {}", root.path.string(), root.error);
      return false;
    }
    root.handle = handle;
    root.instance_root = instance->root;
    root.state = SceneRootState::Ready;
    if (this->state_) {
      this->state_->pending_loads.erase(entity);
    }
    hierro::log::info(
      "scene",
      "{}: entities={} meshes={} textures={}",
      (!root.path.empty() ? root.path : asset->path).filename().string(),
      static_cast<uint32_t>(instance->entities.size()),
      static_cast<uint32_t>(asset->meshes.size()),
      static_cast<uint32_t>(asset->textures.size())
    );
    return true;
  };

  app.add_system(Stage::PreUpdate, [this, instantiate_from_handle](World& world) -> hierro::Status {
    auto& registry = world.registry();
    auto view = registry.view<SceneRoot>();
    for (const auto entity : view) {
      auto& root = view.get<SceneRoot>(entity);
      if (root.state == SceneRootState::Pending) {
        if (root.handle.valid()) {
          const auto* assets = world.try_resource<Assets<GltfAsset>>();
          if (assets && assets->get(root.handle)) {
            (void)instantiate_from_handle(world, entity, root, root.handle);
            continue;
          }
          root.state = SceneRootState::Loading;
          if (this->state_) {
            this->state_->pending_loads[entity] = root.handle;
          }
          continue;
        }
        if (root.path.empty()) {
          root.state = SceneRootState::Failed;
          root.error = "SceneRoot path is empty";
          hierro::log::error("scene", "failed to load scene root: {}", root.error);
          continue;
        }
        // Reuse a blueprint that was already uploaded by any other SceneRoot,
        // whether it arrived synchronously or through AssetServer.
        if (const auto cached = find_cached_gltf_asset(world, root.path); cached.valid()) {
          (void)instantiate_from_handle(world, entity, root, cached);
          continue;
        }
        auto* server = world.try_resource<AssetServer>();
        if (root.sync || !server) {
          auto handle = load_gltf_asset(world, root.path);
          if (!handle) {
            root.state = SceneRootState::Failed;
            root.error = handle.error().message;
            hierro::log::error("scene", "failed to load {}: {}", root.path.string(), root.error);
            continue;
          }
          (void)instantiate_from_handle(world, entity, root, *handle);
          continue;
        }
        root.handle = server->load<GltfAsset>(world, root.path);
        if (!root.handle.valid()) {
          root.state = SceneRootState::Failed;
          root.error = "AssetServer could not start loading " + root.path.string();
          hierro::log::error("scene", "failed to load {}: {}", root.path.string(), root.error);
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
      if (!root.handle.valid()) {
        root.state = SceneRootState::Failed;
        root.error = "SceneRoot has no valid asset handle";
        if (this->state_) {
          this->state_->pending_loads.erase(entity);
        }
        continue;
      }
      // SceneRoot(handle) instances and AssetServer loads share the same
      // publishing point: once the blueprint lands in Assets<GltfAsset>, every
      // root clones its own hierarchy from the shared GPU-resident asset.
      const auto* assets = world.try_resource<Assets<GltfAsset>>();
      if (assets && assets->get(root.handle)) {
        (void)instantiate_from_handle(world, entity, root, root.handle);
        continue;
      }
      auto* server = world.try_resource<AssetServer>();
      if (!server) {
        // The handle may be produced by a custom producer that inserts into
        // Assets<GltfAsset> directly; keep polling instead of failing.
        continue;
      }
      switch (server->load_state(root.handle)) {
        case LoadState::Loaded:
          (void)instantiate_from_handle(world, entity, root, root.handle);
          break;
        case LoadState::Failed:
          root.state = SceneRootState::Failed;
          root.error = server->last_error(root.handle);
          if (this->state_) {
            this->state_->pending_loads.erase(entity);
          }
          hierro::log::error(
            "scene",
            "failed to load {}: {}",
            root.path.empty() ? "<asset handle>" : root.path.string(),
            root.error
          );
          break;
        case LoadState::NotLoaded:
        case LoadState::Loading:
          break;
      }
    }
    if (this->state_ && !this->state_->pending_loads.empty()) {
      auto& pending = this->state_->pending_loads;
      for (auto it = pending.begin(); it != pending.end();) {
        const auto entity = it->first;
        const auto* root = registry.valid(entity) ? registry.try_get<SceneRoot>(entity) : nullptr;
        if (root && root->state != SceneRootState::Ready && root->state != SceneRootState::Failed) {
          ++it;
          continue;
        }
        it = pending.erase(it);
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
          ui.slider_float("Ambient intensity", environment->ambient_intensity, 0.f, 2.f);
          const std::array<std::string_view, 3> diffuse_models { "Eon", "Burley", "Lambert" };
          int diffuse_model = static_cast<int>(environment->diffuse_model);
          if (ui.combo("Diffuse model", diffuse_model, diffuse_models)) {
            environment->diffuse_model = static_cast<DiffuseModel>(diffuse_model);
          }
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
