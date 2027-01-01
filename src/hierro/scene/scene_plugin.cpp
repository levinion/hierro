#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/render_quality.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include "hierro/core/spatial/transform.hpp"
#include "hierro/core/asset/type_registry.hpp"
#ifdef HIERRO_HAS_IPC
  #include "hierro/ipc/json_helpers.hpp"
  #include "hierro/ipc/remote_plugin.hpp"
#endif
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/scene/asset/environment_map.hpp"
#include "hierro/scene/asset/gltf_loader.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/app/mesh_asset.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/color_chain.hpp"
#include "hierro/scene/scene_startup_sets.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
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

entt::entity
spawn_mesh(World& world, Transform transform, Handle<MeshAsset> mesh, MaterialHandle material) {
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
    if (binding.material == renderer.material) {
      return;
    }
    this->retain_material(renderer.material);
    this->release_material(registry, binding.material);
    binding = Binding { renderer.material };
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
    this->release_material(registry, found->second.material);
    this->bindings.erase(found);
  }

  bool instantiate_scene_root(
    World& world,
    entt::entity entity,
    SceneRoot& root,
    Handle<GltfAsset> handle
  ) {
    auto* assets = world.try_resource<Assets<GltfAsset>>();
    const auto* asset = assets ? assets->get(handle) : nullptr;
    if (!asset) {
      root.state = SceneRootState::Failed;
      root.error = "cached glTF blueprint is not available";
      this->pending_loads.erase(entity);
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
      this->pending_loads.erase(entity);
      hierro::log::error("scene", "failed to instantiate {}: {}", root.path.string(), root.error);
      return false;
    }
    root.handle = handle;
    root.instance_root = instance->root;
    root.state = SceneRootState::Ready;
    this->pending_loads.erase(entity);
    hierro::log::info(
      "scene",
      "{}: entities={} meshes={} textures={}",
      (!root.path.empty() ? root.path : asset->path).filename().string(),
      static_cast<uint32_t>(instance->entities.size()),
      static_cast<uint32_t>(asset->meshes.size()),
      static_cast<uint32_t>(asset->textures.size())
    );
    return true;
  }

  void handle_pending_root(World& world, entt::entity entity, SceneRoot& root) {
    if (root.handle.valid()) {
      const auto* assets = world.try_resource<Assets<GltfAsset>>();
      if (assets && assets->get(root.handle)) {
        (void)this->instantiate_scene_root(world, entity, root, root.handle);
        return;
      }
      root.state = SceneRootState::Loading;
      this->pending_loads[entity] = root.handle;
      return;
    }
    if (root.path.empty()) {
      root.state = SceneRootState::Failed;
      root.error = "SceneRoot path is empty";
      hierro::log::error("scene", "failed to load scene root: {}", root.error);
      return;
    }
    // Reuse a blueprint that was already uploaded by any other SceneRoot,
    // whether it arrived synchronously or through AssetServer.
    if (const auto cached = find_cached_gltf_asset(world, root.path); cached.valid()) {
      (void)this->instantiate_scene_root(world, entity, root, cached);
      return;
    }
    auto* server = world.try_resource<AssetServer>();
    if (root.sync || !server) {
      auto handle = load_gltf_asset(world, root.path);
      if (!handle) {
        root.state = SceneRootState::Failed;
        root.error = handle.error().message;
        hierro::log::error("scene", "failed to load {}: {}", root.path.string(), root.error);
        return;
      }
      (void)this->instantiate_scene_root(world, entity, root, *handle);
      return;
    }
    root.handle = server->load<GltfAsset>(world, root.path);
    if (!root.handle.valid()) {
      root.state = SceneRootState::Failed;
      root.error = "AssetServer could not start loading " + root.path.string();
      hierro::log::error("scene", "failed to load {}: {}", root.path.string(), root.error);
      return;
    }
    root.state = SceneRootState::Loading;
    this->pending_loads[entity] = root.handle;
  }

  void handle_loading_root(World& world, entt::entity entity, SceneRoot& root) {
    if (!root.handle.valid()) {
      root.state = SceneRootState::Failed;
      root.error = "SceneRoot has no valid asset handle";
      this->pending_loads.erase(entity);
      return;
    }
    // SceneRoot(handle) instances and AssetServer loads share the same
    // publishing point: once the blueprint lands in Assets<GltfAsset>, every
    // root clones its own hierarchy from the shared GPU-resident asset.
    const auto* assets = world.try_resource<Assets<GltfAsset>>();
    if (assets && assets->get(root.handle)) {
      (void)this->instantiate_scene_root(world, entity, root, root.handle);
      return;
    }
    auto* server = world.try_resource<AssetServer>();
    if (!server) {
      // The handle may be produced by a custom producer that inserts into
      // Assets<GltfAsset> directly; keep polling instead of failing.
      return;
    }
    switch (server->load_state(root.handle)) {
      case LoadState::Loaded:
        (void)this->instantiate_scene_root(world, entity, root, root.handle);
        break;
      case LoadState::Failed:
        root.state = SceneRootState::Failed;
        root.error = server->last_error(root.handle);
        this->pending_loads.erase(entity);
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

  void prune_pending_loads(entt::registry& registry) {
    if (this->pending_loads.empty()) {
      return;
    }
    for (auto it = this->pending_loads.begin(); it != this->pending_loads.end();) {
      const auto entity = it->first;
      const auto* root = registry.valid(entity) ? registry.try_get<SceneRoot>(entity) : nullptr;
      if (root && root->state != SceneRootState::Ready && root->state != SceneRootState::Failed) {
        ++it;
        continue;
      }
      it = this->pending_loads.erase(it);
    }
  }

  hierro::Status update_scene_roots(World& world) {
    auto& registry = world.registry();
    auto view = registry.view<SceneRoot>();
    for (const auto entity : view) {
      auto& root = view.get<SceneRoot>(entity);
      if (root.state == SceneRootState::Pending) {
        this->handle_pending_root(world, entity, root);
        continue;
      }
      if (root.state == SceneRootState::Loading) {
        this->handle_loading_root(world, entity, root);
      }
    }
    this->prune_pending_loads(registry);
    return hierro::Ok();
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

namespace {

const JsonValue* scene_member(const JsonValue& value, std::string_view key) {
  const auto* object = value.get_if<JsonValue::object_t>();
  if (!object) {
    return nullptr;
  }
  const auto found = object->find(key);
  return found == object->end() ? nullptr : &found->second;
}

Status read_patch_bool(const JsonValue& patch, std::string_view key, bool& out) {
  const auto* value = scene_member(patch, key);
  if (!value) {
    return Ok();
  }
  if (!value->is_boolean()) {
    return InvalidArgument("'" + std::string(key) + "' must be a boolean");
  }
  out = value->get<bool>();
  return Ok();
}

Status read_patch_float(const JsonValue& patch, std::string_view key, float& out) {
  const auto* value = scene_member(patch, key);
  if (!value) {
    return Ok();
  }
  if (!value->is_number()) {
    return InvalidArgument("'" + std::string(key) + "' must be a number");
  }
  const double raw = value->get<double>();
  if (
    !std::isfinite(raw) || raw > double(std::numeric_limits<float>::max())
    || raw < double(std::numeric_limits<float>::lowest())
  ) {
    return InvalidArgument("'" + std::string(key) + "' must be a finite number");
  }
  out = static_cast<float>(raw);
  return Ok();
}

void register_scene_component_hooks(TypeRegistry& types) {
  types.register_component(
    "SceneRoot",
    TypeRegistry::ComponentOps {
      .has =
        [](const World& world, entt::entity entity) {
          return world.valid(entity) && world.registry().all_of<SceneRoot>(entity);
        },
      .get =
        [](const World& world, entt::entity entity) -> StatusOr<JsonValue> {
          if (!world.valid(entity) || !world.registry().all_of<SceneRoot>(entity)) {
            return NotFound("component 'SceneRoot' is not present on the entity");
          }
          const auto& root = world.registry().get<SceneRoot>(entity);
          std::string path = root.path.generic_string();
          if (path.empty() && root.handle.valid()) {
            if (const auto* server = world.try_resource<AssetServer>(); server) {
              if (const auto logical = server->path_of(root.handle); logical) {
                path = *logical;
              }
            }
          }
          JsonValue result(JsonValue::object_t {});
          result["path"] = path;
          result["sync"] = root.sync;
          result["spawn_lights"] = root.spawn_lights;
          result["spawn_cameras"] = root.spawn_cameras;
          result["activate_cameras"] = root.activate_cameras;
          return result;
        },
      .insert_or_patch =
        [](World& world, entt::entity entity, const JsonValue& patch) -> Status {
          if (!world.valid(entity)) {
            return NotFound("entity is not alive");
          }
          if (!patch.is_object()) {
            return InvalidArgument("SceneRoot patch must be an object");
          }
          const auto* existing = world.registry().try_get<SceneRoot>(entity);
          std::filesystem::path path =
            existing ? existing->path : std::filesystem::path {};
          if (path.empty() && existing && existing->handle.valid()) {
            if (const auto* server = world.try_resource<AssetServer>(); server) {
              if (const auto logical = server->path_of(existing->handle); logical) {
                path = std::filesystem::path(*logical);
              }
            }
          }
          bool sync = existing ? existing->sync : false;
          bool spawn_lights = existing ? existing->spawn_lights : true;
          bool spawn_cameras = existing ? existing->spawn_cameras : true;
          bool activate_cameras = existing ? existing->activate_cameras : false;
          if (const auto* path_value = scene_member(patch, "path"); path_value) {
            if (!path_value->is_string()) {
              return InvalidArgument("SceneRoot 'path' must be a string");
            }
            path = std::filesystem::path(path_value->get<std::string>());
          }
          if (path.empty()) {
            return InvalidArgument("SceneRoot requires a non-empty 'path'");
          }
          HIERRO_RETURN_IF_ERROR(read_patch_bool(patch, "sync", sync));
          HIERRO_RETURN_IF_ERROR(read_patch_bool(patch, "spawn_lights", spawn_lights));
          HIERRO_RETURN_IF_ERROR(read_patch_bool(patch, "spawn_cameras", spawn_cameras));
          HIERRO_RETURN_IF_ERROR(
            read_patch_bool(patch, "activate_cameras", activate_cameras)
          );
          if (
            existing && existing->instance_root != entt::null
            && world.valid(existing->instance_root)
          ) {
            world.despawn_recursive(existing->instance_root);
          }
          SceneRoot updated(path, sync);
          updated.spawn_lights = spawn_lights;
          updated.spawn_cameras = spawn_cameras;
          updated.activate_cameras = activate_cameras;
          world.emplace_or_replace<SceneRoot>(entity, std::move(updated));
          world.mark_changed<SceneRoot>(entity);
          return Ok();
        },
      .remove =
        [](World& world, entt::entity entity) {
          if (!world.valid(entity) || !world.registry().all_of<SceneRoot>(entity)) {
            return false;
          }
          world.registry().remove<SceneRoot>(entity);
          return true;
        },
    }
  );

  types.register_component(
    "EnvironmentMap",
    TypeRegistry::ComponentOps {
      .has =
        [](const World& world, entt::entity entity) {
          return world.valid(entity) && world.registry().all_of<EnvironmentMap>(entity);
        },
      .get =
        [](const World& world, entt::entity entity) -> StatusOr<JsonValue> {
          if (!world.valid(entity) || !world.registry().all_of<EnvironmentMap>(entity)) {
            return NotFound("component 'EnvironmentMap' is not present on the entity");
          }
          const auto& environment = world.registry().get<EnvironmentMap>(entity);
          std::string path;
          if (environment.asset.valid()) {
            if (const auto* server = world.try_resource<AssetServer>(); server) {
              if (const auto logical = server->path_of(environment.asset); logical) {
                path = *logical;
              }
            }
          }
          JsonValue result(JsonValue::object_t {});
          result["path"] = path;
          result["intensity"] = double(environment.intensity);
          result["rotation_radians"] = double(environment.rotation_radians);
          return result;
        },
      .insert_or_patch =
        [](World& world, entt::entity entity, const JsonValue& patch) -> Status {
          if (!world.valid(entity)) {
            return NotFound("entity is not alive");
          }
          if (!patch.is_object()) {
            return InvalidArgument("EnvironmentMap patch must be an object");
          }
          auto* existing = world.registry().try_get<EnvironmentMap>(entity);
          EnvironmentMap next = existing ? *existing : EnvironmentMap {};
          if (const auto* path_value = scene_member(patch, "path"); path_value) {
            if (!path_value->is_string()) {
              return InvalidArgument("EnvironmentMap 'path' must be a string");
            }
            const auto path = path_value->get<std::string>();
            if (path.empty()) {
              return InvalidArgument("EnvironmentMap 'path' must not be empty");
            }
            auto* server = world.try_resource<AssetServer>();
            if (!server) {
              return FailedPrecondition("EnvironmentMap path requires AssetServer");
            }
            const auto handle = server->load<EnvironmentMapAsset>(world, path);
            if (!handle.valid()) {
              return InvalidArgument(
                "AssetServer could not start loading EnvironmentMap '" + path + "'"
              );
            }
            next.asset = handle;
          }
          HIERRO_RETURN_IF_ERROR(read_patch_float(patch, "intensity", next.intensity));
          HIERRO_RETURN_IF_ERROR(
            read_patch_float(patch, "rotation_radians", next.rotation_radians)
          );
          if (existing) {
            *existing = next;
            world.mark_changed<EnvironmentMap>(entity);
          } else {
            world.emplace<EnvironmentMap>(entity, next);
          }
          return Ok();
        },
      .remove =
        [](World& world, entt::entity entity) {
          if (!world.valid(entity) || !world.registry().all_of<EnvironmentMap>(entity)) {
            return false;
          }
          world.registry().remove<EnvironmentMap>(entity);
          return true;
        },
    }
  );
}

void register_scene_asset_loaders(AssetServer& server) {
  server.register_loader<EnvironmentMapAsset, EnvironmentMapCpuData>(
    { ".hdr" },
    [](const std::filesystem::path& path) -> hierro::StatusOr<EnvironmentMapCpuData> {
      return load_environment_map_cpu(path);
    },
    [](World& world, EnvironmentMapCpuData&& data, Handle<EnvironmentMapAsset> handle)
      -> hierro::StatusOr<EnvironmentMapAsset> {
      return commit_environment_map(world, std::move(data), handle);
    }
  );
  server.register_loader<GltfAsset, GltfLoadJob>(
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

void draw_camera_environment_panel(World& world, DebugUi& ui) {
  if (const auto* camera = world.try_resource<FrameCamera>(); camera) {
    ui.text(
      "Position: " + std::to_string(camera->camera_pos.x) + ", "
      + std::to_string(camera->camera_pos.y) + ", " + std::to_string(camera->camera_pos.z)
    );
    ui.text("FOV: " + std::to_string(camera->fov_y_deg));
  }
  if (auto* environment = world.try_resource<Environment>(); environment) {
    ui.slider_float("Ambient intensity", environment->ambient_intensity, 0.f, 2.f);
    const std::array<std::string_view, 3> diffuse_models { "Eon", "Burley", "Lambert" };
    int diffuse_model = static_cast<int>(environment->diffuse_model);
    if (ui.combo("Diffuse model", diffuse_model, diffuse_models)) {
      environment->diffuse_model = static_cast<DiffuseModel>(diffuse_model);
    }
  }
  auto sun_view = world.registry().view<DirectionalLight>();
  if (!sun_view.empty()) {
    auto& sun = sun_view.get<DirectionalLight>(*sun_view.begin());
    ui.slider_float("Sun intensity", sun.intensity, 0.f, 10.f);
    ui.slider_float("Sun red", sun.color.x, 0.f, 1.f);
    ui.slider_float("Sun green", sun.color.y, 0.f, 1.f);
    ui.slider_float("Sun blue", sun.color.z, 0.f, 1.f);
    ui.checkbox("Sun casts shadows", sun.cast_shadows);
  }
}

hierro::Status run_scene_extract(World& world) {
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

#ifdef HIERRO_HAS_IPC
void register_scene_remote_methods(RemoteServer& remote) {
  remote.register_method(
    "render/set_quality",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      const auto* preset_value = ipc_json::member(params, "preset");
      if (!preset_value || !preset_value->is_string()) {
        return InvalidArgument("render/set_quality requires a string preset");
      }
      const auto preset_text = preset_value->get<std::string>();
      const auto parsed = parse_render_quality(preset_text);
      if (!parsed) {
        return InvalidArgument("unknown quality preset: " + preset_text);
      }
      apply_render_quality(world, *parsed);
      IpcJson result;
      result["ok"] = true;
      result["preset"] = std::string(render_quality_name(*parsed));
      return result;
    }
  );
}
#endif

hierro::Status resolve_scene_color_chain(World& world) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  auto& targets = world.ensure_resource<SceneTargets>();
  auto& chain = world.ensure_resource<SceneColorChain>();
  chain.resolve(render->graph(), targets);
  return hierro::Ok();
}

} // namespace

hierro::Status ScenePlugin::build(App& app) {
  auto& world = app.world();
  auto& types = world.ensure_resource<TypeRegistry>();
  types.register_component<Name>("Name");
  types.register_component<DirectionalLight>("DirectionalLight");
  types.register_component<PointLight>("PointLight");
  types.register_component<SpotLight>("SpotLight");
  types.register_component<Camera>("Camera");
  types.register_component<AmbientOcclusion>("AmbientOcclusion");
  types.register_component<ContactShadows>("ContactShadows");
  types.register_component<ScreenSpaceReflections>("ScreenSpaceReflections");
  types.register_component<ScreenSpaceGi>("ScreenSpaceGi");
  types.register_component<TemporalAntiAliasing>("TemporalAntiAliasing");
  types.register_component<Bloom>("Bloom");
  types.register_component<Skybox>("Skybox");
  register_scene_component_hooks(types);
  app.configure_set<scene_startup_sets::ScreenSpace>(Stage::Startup)
    .after<render_startup_sets::PostMain>();
  app.configure_set<scene_startup_sets::Transparent>(Stage::Startup)
    .after<scene_startup_sets::ScreenSpace>();
  app.configure_set<scene_startup_sets::AntiAliasing>(Stage::Startup)
    .after<scene_startup_sets::Transparent>();
  app.configure_set<scene_startup_sets::Effects>(Stage::Startup)
    .after<scene_startup_sets::AntiAliasing>()
    .before<render_startup_sets::PostProcess>();
  app.configure_set<ExtractEffectsSet>(Stage::RenderExtract).after<ExtractCoreSet>();
  app.configure_set<ExtractColorResolveSet>(Stage::RenderExtract).after<ExtractEffectsSet>();
  world.register_required<MeshRenderer, Transform>();
  world.register_required<MeshRenderer, Visibility>();
  world.register_required<Camera, Transform>();
  world.register_required<DirectionalLight, Transform>();
  world.register_required<PointLight, Transform>();
  world.register_required<SpotLight, Transform>();
  world.register_required<SceneRoot, Transform>();

  world.ensure_resource<Assets<StandardMaterial>>();
  world.ensure_resource<Assets<MeshAsset>>();
  world.ensure_resource<Assets<GltfAsset>>();
  world.ensure_resource<Assets<EnvironmentMapAsset>>();
  app.add_event<AssetEvent<GltfAsset>>();
  app.add_event<AssetEvent<EnvironmentMapAsset>>();
  if (!this->state_) {
    this->state_ = std::make_unique<State>(world.registry());
  }
  if (auto* server = world.try_resource<AssetServer>(); server) {
    register_scene_asset_loaders(*server);
  }

  app.add_system(Stage::PreUpdate, [this](World& target) -> hierro::Status {
    return this->state_ ? this->state_->update_scene_roots(target) : hierro::Ok();
  });

  world.ensure_resource<SceneTargets>();
  world.ensure_resource<SceneColorChain>();
  world.ensure_resource<Environment>();
  world.ensure_resource<FrameCamera>();
  world.ensure_resource<FrameLights>();
  world.ensure_resource<FrameDraws>();
  world.ensure_resource<VisibleDraws>();
  world.ensure_resource<FrameViews>();

  app.add_system(Stage::Startup, [](World& target) {
    register_debug_panel_if_present(
      target, "Camera & Environment", 100, false, draw_camera_environment_panel
    );
  });
  app.add_system(Stage::Startup, [](World& target) -> hierro::Status {
#ifdef HIERRO_HAS_IPC
    if (auto* remote = target.try_resource<RemoteServer>()) {
      register_scene_remote_methods(*remote);
    }
#else
    (void)target;
#endif
    return hierro::Ok();
  });
  app.add_system(Stage::Startup, [](World& target) {
    register_debug_panel_if_present(
      target,
      "Quality Preset",
      175,
      false,
      [](World& world, DebugUi& ui) {
        static constexpr std::array<std::string_view, 3> kQualityLabels {
          "Low",
          "Medium",
          "High",
        };
        const auto* state = world.try_resource<RenderQualityState>();
        const auto current = state ? state->preset : RenderQuality::High;
        int preset_index = static_cast<int>(current);
        if (ui.combo("Quality Preset", preset_index, kQualityLabels)) {
          if (preset_index >= 0 && preset_index < 3) {
            apply_render_quality(world, static_cast<RenderQuality>(preset_index));
          }
        }
      }
    );
  });

  app
    .add_system(Stage::RenderExtract, [](World& target) -> hierro::Status {
      return run_scene_extract(target);
    })
    .named("scene_extract")
    .in_set<ExtractCoreSet>();
  app
    .add_system(Stage::RenderExtract, [](World& target) -> hierro::Status {
      return resolve_scene_color_chain(target);
    })
    .named("resolve_scene_color_chain")
    .in_set<ExtractColorResolveSet>();
  return hierro::Ok();
}

} // namespace hierro
