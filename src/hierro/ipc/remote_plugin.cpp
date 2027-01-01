#include "hierro/ipc/remote_plugin.hpp"

#include "hierro/core/ecs/app.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/asset/scene_io.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/ipc/input_remote.hpp"
#include "hierro/ipc/registry.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace hierro {
namespace {

struct StepState {
  bool active = false;
  uint32_t frames_remaining = 0;
  uint32_t total_frames = 0;
  uint64_t last_counted_frame = 0;
  std::optional<float> saved_fixed_delta;
  IpcReplyFn reply;
};

IpcJson time_json(const Time& time) {
  IpcJson result;
  result["paused"] = time.paused;
  result["time_scale"] = double(time.time_scale);
  if (time.fixed_delta) {
    result["fixed_delta"] = double(*time.fixed_delta);
  } else {
    result["fixed_delta"] = IpcJson(nullptr);
  }
  result["frame_count"] = IpcJson(static_cast<uint64_t>(time.frame_count));
  result["elapsed_seconds"] = time.elapsed_seconds;
  result["delta_seconds"] = double(time.delta_seconds);
  return result;
}

StatusOr<uint32_t> required_entity_id(const IpcJson& params) {
  const auto* value = ipc_json::member(params, "entity");
  if (!value) {
    return InvalidArgument("missing 'entity' parameter");
  }
  const auto id = ipc_json::uint32(*value);
  if (!id) {
    return InvalidArgument("'entity' parameter must be an unsigned 32-bit integer");
  }
  return *id;
}

struct ComponentRef {
  std::string name;
  const TypeRegistry::ComponentOps* ops = nullptr;
};

StatusOr<std::vector<ComponentRef>> resolve_components(
  const TypeRegistry& registry,
  const std::vector<std::string>& names
) {
  std::vector<ComponentRef> refs;
  refs.reserve(names.size());
  for (const auto& name : names) {
    const auto* ops = registry.find_component(name);
    if (!ops) {
      return InvalidArgument("unknown component: " + name);
    }
    refs.push_back(ComponentRef { name, ops });
  }
  return refs;
}

StatusOr<IpcJson> component_object(
  const World& world,
  entt::entity entity,
  const std::vector<ComponentRef>& refs
) {
  IpcJson components(IpcJson::object_t {});
  for (const auto& ref : refs) {
    if (!ref.ops->has(world, entity)) {
      continue;
    }
    HIERRO_ASSIGN_OR_RETURN(auto value, ref.ops->get(world, entity));
    components[ref.name] = std::move(value);
  }
  return components;
}

StatusOr<IpcJson> world_list(RemoteServer& server, World& world, const IpcJson& params) {
  const auto& registry = server.registry();
  IpcJson result;
  result["components"] = ipc_json::string_array(registry.component_names());
  result["resources"] = ipc_json::string_array(registry.resource_names());
  const bool include_entities =
    [&]() {
      const auto* value = ipc_json::member(params, "entities");
      return value && value->is_boolean() && value->get<bool>();
    }();
  uint64_t entity_count = 0;
  IpcJson::array_t entities;
  const auto& storage = world.registry().storage<entt::entity>();
  for (const auto entity : storage) {
    if (!world.valid(entity)) {
      continue;
    }
    ++entity_count;
    if (include_entities) {
      entities.emplace_back(static_cast<uint32_t>(entt::to_integral(entity)));
    }
  }
  result["entity_count"] = IpcJson(entity_count);
  if (include_entities) {
    result["entities"] = IpcJson(std::move(entities));
  }
  return result;
}

StatusOr<IpcJson> world_query(RemoteServer& server, World& world, const IpcJson& params) {
  const auto& registry = server.registry();
  HIERRO_ASSIGN_OR_RETURN(auto with_names, ipc_json::string_list(params, "with", false));
  HIERRO_ASSIGN_OR_RETURN(auto without_names, ipc_json::string_list(params, "without", false));
  HIERRO_ASSIGN_OR_RETURN(auto component_names, ipc_json::string_list(params, "components", false));
  HIERRO_ASSIGN_OR_RETURN(auto with_refs, resolve_components(registry, with_names));
  HIERRO_ASSIGN_OR_RETURN(auto without_refs, resolve_components(registry, without_names));
  if (component_names.empty()) {
    component_names = registry.component_names();
  }
  HIERRO_ASSIGN_OR_RETURN(auto output_refs, resolve_components(registry, component_names));

  struct Match {
    uint32_t id = 0;
    IpcJson json;
  };
  std::vector<Match> matches;
  const auto& storage = world.registry().storage<entt::entity>();
  for (const auto entity : storage) {
    if (!world.valid(entity)) {
      continue;
    }
    const bool has_all_with =
      std::all_of(with_refs.begin(), with_refs.end(), [&](const ComponentRef& ref) {
        return ref.ops->has(world, entity);
      });
    if (!has_all_with) {
      continue;
    }
    const bool has_any_without =
      std::any_of(without_refs.begin(), without_refs.end(), [&](const ComponentRef& ref) {
        return ref.ops->has(world, entity);
      });
    if (has_any_without) {
      continue;
    }
    HIERRO_ASSIGN_OR_RETURN(auto components, component_object(world, entity, output_refs));
    const auto id = static_cast<uint32_t>(entt::to_integral(entity));
    IpcJson entry;
    entry["entity"] = IpcJson(id);
    entry["components"] = std::move(components);
    matches.push_back(Match { id, std::move(entry) });
  }
  std::sort(matches.begin(), matches.end(), [](const Match& a, const Match& b) {
    return a.id < b.id;
  });
  IpcJson::array_t result;
  result.reserve(matches.size());
  for (auto& match : matches) {
    result.emplace_back(std::move(match.json));
  }
  return IpcJson(std::move(result));
}

StatusOr<IpcJson> world_get(RemoteServer& server, World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto id, required_entity_id(params));
  const auto entity = static_cast<entt::entity>(id);
  if (!world.valid(entity)) {
    return NotFound("entity is not alive");
  }
  const auto& registry = server.registry();
  HIERRO_ASSIGN_OR_RETURN(auto component_names, ipc_json::string_list(params, "components", false));
  if (component_names.empty()) {
    component_names = registry.component_names();
  }
  HIERRO_ASSIGN_OR_RETURN(auto refs, resolve_components(registry, component_names));
  HIERRO_ASSIGN_OR_RETURN(auto components, component_object(world, entity, refs));
  IpcJson result;
  result["entity"] = IpcJson(id);
  result["components"] = std::move(components);
  return result;
}

StatusOr<IpcJson> world_insert(RemoteServer& server, World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto id, required_entity_id(params));
  const auto entity = static_cast<entt::entity>(id);
  if (!world.valid(entity)) {
    return NotFound("entity is not alive");
  }
  HIERRO_ASSIGN_OR_RETURN(const auto component, ipc_json::required_string(params, "component"));
  const auto* value = ipc_json::member(params, "value");
  if (!value) {
    return InvalidArgument("missing 'value' parameter");
  }
  const auto* ops = server.registry().find_component(component);
  if (!ops) {
    return InvalidArgument("unknown component: " + component);
  }
  HIERRO_RETURN_IF_ERROR(ops->insert_or_patch(world, entity, *value));
  IpcJson result;
  result["entity"] = IpcJson(id);
  result["component"] = component;
  return result;
}

StatusOr<IpcJson> world_remove(RemoteServer& server, World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto id, required_entity_id(params));
  const auto entity = static_cast<entt::entity>(id);
  if (!world.valid(entity)) {
    return NotFound("entity is not alive");
  }
  HIERRO_ASSIGN_OR_RETURN(const auto component, ipc_json::required_string(params, "component"));
  const auto* ops = server.registry().find_component(component);
  if (!ops) {
    return InvalidArgument("unknown component: " + component);
  }
  const bool removed = ops->remove(world, entity);
  IpcJson result;
  result["entity"] = IpcJson(id);
  result["component"] = component;
  result["removed"] = removed;
  return result;
}

StatusOr<IpcJson> world_spawn(RemoteServer& server, World& world, const IpcJson& params) {
  const auto* components = ipc_json::member(params, "components");
  if (!components) {
    return InvalidArgument("missing 'components' parameter");
  }
  const auto* object = components->get_if<IpcJson::object_t>();
  if (!object) {
    return InvalidArgument("'components' must be an object");
  }
  const auto entity = world.spawn();
  for (const auto& [name, value] : *object) {
    const auto* ops = server.registry().find_component(name);
    if (!ops) {
      world.despawn(entity);
      return InvalidArgument("unknown component: " + name);
    }
    const auto status = ops->insert_or_patch(world, entity, value);
    if (!status) {
      world.despawn(entity);
      return std::unexpected(status.error());
    }
  }
  IpcJson result;
  result["entity"] = IpcJson(static_cast<uint32_t>(entt::to_integral(entity)));
  return result;
}

StatusOr<IpcJson> world_despawn(World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto id, required_entity_id(params));
  const auto entity = static_cast<entt::entity>(id);
  const bool valid = world.valid(entity);
  if (valid) {
    world.despawn(entity);
  }
  IpcJson result;
  result["despawned"] = valid;
  return result;
}

StatusOr<std::vector<entt::entity>>
parse_entity_id_list(const IpcJson& params, std::string_view key) {
  const auto* value = ipc_json::member(params, key);
  if (!value || value->is_null()) {
    return std::vector<entt::entity> {};
  }
  const auto* array = value->get_if<IpcJson::array_t>();
  if (!array) {
    return InvalidArgument("'" + std::string(key) + "' must be an array of entity ids");
  }
  std::vector<entt::entity> result;
  result.reserve(array->size());
  for (const auto& item : *array) {
    const auto id = ipc_json::uint32(item);
    if (!id) {
      return InvalidArgument("'" + std::string(key) + "' must contain only entity ids");
    }
    result.push_back(static_cast<entt::entity>(*id));
  }
  return result;
}

StatusOr<IpcJson> world_save_scene(World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto path_value, ipc_json::optional_string(params, "path"));
  HIERRO_ASSIGN_OR_RETURN(const auto roots, parse_entity_id_list(params, "roots"));
  const std::span<const entt::entity> root_span(roots);
  if (path_value) {
    if (path_value->empty()) {
      return InvalidArgument("world/save_scene 'path' must not be empty");
    }
    HIERRO_RETURN_IF_ERROR(save_scene_file(world, *path_value, root_span));
    IpcJson result;
    result["ok"] = true;
    result["path"] = *path_value;
    return result;
  }
  HIERRO_ASSIGN_OR_RETURN(auto scene, serialize_scene(world, root_span));
  IpcJson result;
  result["scene"] = std::move(scene);
  return result;
}

StatusOr<IpcJson> world_load_scene(World& world, const IpcJson& params) {
  entt::entity attach_parent = entt::null;
  if (const auto* parent_value = ipc_json::member(params, "parent");
      parent_value && !parent_value->is_null()) {
    const auto parent_id = ipc_json::uint32(*parent_value);
    if (!parent_id) {
      return InvalidArgument("'parent' must be an entity id");
    }
    attach_parent = static_cast<entt::entity>(*parent_id);
  }
  HIERRO_ASSIGN_OR_RETURN(const auto path_value, ipc_json::optional_string(params, "path"));
  const auto* scene_value = ipc_json::member(params, "scene");
  std::vector<entt::entity> created;
  if (path_value) {
    if (path_value->empty()) {
      return InvalidArgument("world/load_scene 'path' must not be empty");
    }
    HIERRO_ASSIGN_OR_RETURN(created, load_scene_file(world, *path_value, attach_parent));
  } else if (scene_value) {
    HIERRO_ASSIGN_OR_RETURN(created, instantiate_scene(world, *scene_value, attach_parent));
  } else {
    return InvalidArgument("world/load_scene requires 'path' or 'scene'");
  }
  IpcJson::array_t entities;
  entities.reserve(created.size());
  for (const auto entity : created) {
    entities.emplace_back(static_cast<uint32_t>(entt::to_integral(entity)));
  }
  IpcJson result;
  result["ok"] = true;
  result["entities"] = IpcJson(std::move(entities));
  return result;
}

StatusOr<IpcJson>
world_resource_get(RemoteServer& server, const World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto resource, ipc_json::required_string(params, "resource"));
  const auto* ops = server.registry().find_resource(resource);
  if (!ops) {
    return InvalidArgument("unknown resource: " + resource);
  }
  if (!ops->has(world)) {
    return NotFound("resource '" + resource + "' is not present");
  }
  HIERRO_ASSIGN_OR_RETURN(auto value, ops->get(world));
  IpcJson result;
  result["resource"] = resource;
  result["value"] = std::move(value);
  return result;
}

hierro::StatusOr<IpcJson>
world_resource_set(RemoteServer& server, World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto resource, ipc_json::required_string(params, "resource"));
  const auto* value = ipc_json::member(params, "value");
  if (!value) {
    return InvalidArgument("missing 'value' parameter");
  }
  const auto* ops = server.registry().find_resource(resource);
  if (!ops) {
    return InvalidArgument("unknown resource: " + resource);
  }
  HIERRO_RETURN_IF_ERROR(ops->set_or_patch(world, *value));
  IpcJson result;
  result["resource"] = resource;
  return result;
}

void register_core_methods(RemoteServer& server) {
  server.register_method(
    "hierro/methods",
    [&server](World&, const IpcJson&) -> StatusOr<IpcJson> {
      auto names = server.ipc().methods();
      std::sort(names.begin(), names.end());
      return ipc_json::string_array(names);
    }
  );
  server.register_method(
    "app/quit",
    [](World& world, const IpcJson&) -> StatusOr<IpcJson> {
      world.send_event(AppExit { 0 });
      IpcJson result;
      result["ok"] = true;
      return result;
    }
  );
  server.register_method(
    "app/time",
    [](World& world, const IpcJson& params) -> StatusOr<IpcJson> {
      auto* time = world.try_resource<Time>();
      if (!time) {
        return FailedPrecondition("app/time requires TimePlugin");
      }
      bool paused = time->paused;
      float time_scale = time->time_scale;
      std::optional<float> fixed_delta = time->fixed_delta;
      HIERRO_ASSIGN_OR_RETURN(const auto paused_value, ipc_json::optional_bool(params, "paused"));
      if (paused_value) {
        paused = *paused_value;
      }
      HIERRO_ASSIGN_OR_RETURN(
        const auto scale_value,
        ipc_json::optional_float(params, "time_scale")
      );
      if (scale_value) {
        if (*scale_value < 0.f) {
          return InvalidArgument("app/time 'time_scale' must be a non-negative number");
        }
        time_scale = *scale_value;
      }
      if (ipc_json::member(params, "fixed_delta")) {
        HIERRO_ASSIGN_OR_RETURN(
          const auto delta_value,
          ipc_json::optional_positive_float(params, "fixed_delta", true)
        );
        fixed_delta = delta_value;
      }
      time->paused = paused;
      time->time_scale = time_scale;
      time->fixed_delta = fixed_delta;
      return time_json(*time);
    }
  );
  server.register_async_method(
    "app/step",
    [](World& world, const IpcJson& params, IpcReplyFn reply) {
      auto& state = world.ensure_resource<StepState>();
      if (state.active) {
        reply.error(Code::FailedPrecondition, "app/step is already in progress");
        return;
      }
      uint32_t frames = 1;
      if (const auto* value = ipc_json::member(params, "frames"); value) {
        const auto parsed = ipc_json::uint32(*value);
        if (!parsed) {
          reply.error(Code::InvalidArgument, "app/step 'frames' must be a positive integer");
          return;
        }
        frames = *parsed;
      }
      if (frames < 1) {
        reply.error(Code::InvalidArgument, "app/step 'frames' must be at least 1");
        return;
      }
      auto dt_value = ipc_json::optional_positive_float(params, "dt", true);
      if (!dt_value) {
        reply.error(dt_value.error().code, dt_value.error().message);
        return;
      }
      std::optional<float> dt_override = *dt_value;
      auto* time = world.try_resource<Time>();
      if (!time) {
        reply.error(Code::FailedPrecondition, "app/step requires TimePlugin");
        return;
      }
      state.active = true;
      state.frames_remaining = frames;
      state.total_frames = frames;
      state.last_counted_frame = time->frame_count;
      state.saved_fixed_delta = time->fixed_delta;
      state.reply = std::move(reply);
      time->paused = false;
      if (dt_override) {
        time->fixed_delta = *dt_override;
      }
    }
  );
  server.register_method(
    "world/list",
    [&server](World& world, const IpcJson& params) {
      return world_list(server, world, params);
    }
  );
  server.register_method(
    "world/query",
    [&server](World& world, const IpcJson& params) {
      return world_query(server, world, params);
    }
  );
  server.register_method(
    "world/get",
    [&server](World& world, const IpcJson& params) {
      return world_get(server, world, params);
    }
  );
  server.register_method(
    "world/insert",
    [&server](World& world, const IpcJson& params) {
      return world_insert(server, world, params);
    }
  );
  server.register_method(
    "world/remove",
    [&server](World& world, const IpcJson& params) {
      return world_remove(server, world, params);
    }
  );
  server.register_method(
    "world/spawn",
    [&server](World& world, const IpcJson& params) {
      return world_spawn(server, world, params);
    }
  );
  server.register_method(
    "world/despawn",
    [](World& world, const IpcJson& params) {
      return world_despawn(world, params);
    }
  );
  server.register_method(
    "world/save_scene",
    [](World& world, const IpcJson& params) {
      return world_save_scene(world, params);
    }
  );
  server.register_method(
    "world/load_scene",
    [](World& world, const IpcJson& params) {
      return world_load_scene(world, params);
    }
  );
  server.register_method(
    "world/resource/get",
    [&server](World& world, const IpcJson& params) {
      return world_resource_get(server, world, params);
    }
  );
  server.register_method(
    "world/resource/set",
    [&server](World& world, const IpcJson& params) {
      return world_resource_set(server, world, params);
    }
  );
  server.register_method(
    "world/subscribe",
    [&server](World&, const IpcJson& params) -> StatusOr<IpcJson> {
      HIERRO_ASSIGN_OR_RETURN(auto events, ipc_json::string_list(params, "events", true));
      server.ipc().subscribe(server.ipc().current_client_id(), events);
      IpcJson result;
      result["subscribed"] = ipc_json::string_array(events);
      return result;
    }
  );
}

std::string resolve_socket_path(const RemoteConfig& config) {
  if (!config.socket_path.empty()) {
    return config.socket_path;
  }
  if (const char* env = std::getenv("HIERRO_REMOTE_SOCKET"); env && *env != '\0') {
    return env;
  }
  return "/tmp/hierro-" + std::to_string(::getpid()) + ".sock";
}

} // namespace

RemotePlugin::RemotePlugin(RemoteConfig config) : config_(std::move(config)) {}

std::string_view RemotePlugin::name() const {
  return "remote";
}

hierro::Status RemotePlugin::build(App& app) {
  app.world().ensure_resource<TypeRegistry>();
  app.world().ensure_resource<IpcMethodRegistry>();
  auto& server = app.world().ensure_resource<RemoteServer>(&app.world());
  server.bind_world(app.world());
#ifdef HIERRO_PROJECT_VERSION
  server.ipc().register_builtin_methods(HIERRO_PROJECT_VERSION);
#else
  server.ipc().register_builtin_methods("hierro");
#endif
  register_core_methods(server);
  register_input_remote_methods(server, app);
  app.add_system(Stage::Last, [](World& world) -> hierro::Status {
    auto* state = world.try_resource<StepState>();
    if (!state || !state->active) {
      return hierro::Ok();
    }
    auto* time = world.try_resource<Time>();
    if (!time) {
      state->active = false;
      auto reply = std::move(state->reply);
      state->reply = IpcReplyFn {};
      state->saved_fixed_delta.reset();
      reply.error(Code::FailedPrecondition, "app/step requires TimePlugin");
      return hierro::Ok();
    }
    if (time->frame_count <= state->last_counted_frame) {
      return hierro::Ok();
    }
    state->last_counted_frame = time->frame_count;
    if (state->frames_remaining > 0) {
      --state->frames_remaining;
    }
    if (state->frames_remaining > 0) {
      return hierro::Ok();
    }
    time->fixed_delta = state->saved_fixed_delta;
    time->paused = true;
    IpcJson result;
    result["ok"] = true;
    result["frames"] = IpcJson(state->total_frames);
    result["frame_count"] = IpcJson(static_cast<uint64_t>(time->frame_count));
    result["elapsed_seconds"] = time->elapsed_seconds;
    state->active = false;
    state->saved_fixed_delta.reset();
    auto reply = std::move(state->reply);
    state->reply = IpcReplyFn {};
    reply(result);
    return hierro::Ok();
  });
  app.add_system(Stage::First, [](World& world) -> hierro::Status {
    if (auto* remote = world.try_resource<RemoteServer>()) {
      remote->ipc().poll_once(0);
    }
    return hierro::Ok();
  });
  app.add_system(Stage::Shutdown, [](World& world) -> hierro::Status {
    if (auto* remote = world.try_resource<RemoteServer>()) {
      remote->ipc().close();
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

hierro::Status RemotePlugin::finish(App& app) {
  auto* server = app.world().try_resource<RemoteServer>();
  if (!server) {
    return FailedPrecondition("RemotePlugin requires remote server initialization");
  }
  if (auto* registry = app.world().try_resource<IpcMethodRegistry>(); registry) {
    registry->register_all(server->ipc(), app.world());
  }
  if (!this->config_.enabled) {
    return hierro::Ok();
  }
  const auto path = resolve_socket_path(this->config_);
  HIERRO_RETURN_IF_ERROR(server->ipc().listen(path));
  log::info("ipc", "remote listening on {}", path);
  return hierro::Ok();
}

} // namespace hierro
