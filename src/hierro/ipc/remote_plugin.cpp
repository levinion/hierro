#include "hierro/ipc/remote_plugin.hpp"

#include "hierro/core/app.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/log.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace hierro {
namespace {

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

StatusOr<std::string> required_string(const IpcJson& params, std::string_view key) {
  const auto* value = ipc_json::member(params, key);
  if (!value || !value->is_string()) {
    return InvalidArgument("missing string parameter '" + std::string(key) + "'");
  }
  return value->get<std::string>();
}

StatusOr<std::vector<std::string>>
read_string_list(const IpcJson& params, std::string_view key, bool required = false) {
  const auto* value = ipc_json::member(params, key);
  if (!value) {
    if (required) {
      return InvalidArgument("missing '" + std::string(key) + "' parameter");
    }
    return std::vector<std::string> {};
  }
  const auto* array = value->get_if<IpcJson::array_t>();
  if (!array) {
    return InvalidArgument("'" + std::string(key) + "' must be an array of strings");
  }
  std::vector<std::string> names;
  names.reserve(array->size());
  for (const auto& item : *array) {
    if (!item.is_string()) {
      return InvalidArgument("'" + std::string(key) + "' must contain only strings");
    }
    names.push_back(item.get<std::string>());
  }
  return names;
}

struct ComponentRef {
  std::string name;
  const RemoteRegistry::ComponentOps* ops = nullptr;
};

StatusOr<std::vector<ComponentRef>> resolve_components(
  const RemoteRegistry& registry,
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
  HIERRO_ASSIGN_OR_RETURN(auto with_names, read_string_list(params, "with"));
  HIERRO_ASSIGN_OR_RETURN(auto without_names, read_string_list(params, "without"));
  HIERRO_ASSIGN_OR_RETURN(auto component_names, read_string_list(params, "components"));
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
  HIERRO_ASSIGN_OR_RETURN(auto component_names, read_string_list(params, "components"));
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
  HIERRO_ASSIGN_OR_RETURN(const auto component, required_string(params, "component"));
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
  HIERRO_ASSIGN_OR_RETURN(const auto component, required_string(params, "component"));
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

StatusOr<IpcJson>
world_resource_get(RemoteServer& server, const World& world, const IpcJson& params) {
  HIERRO_ASSIGN_OR_RETURN(const auto resource, required_string(params, "resource"));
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
  HIERRO_ASSIGN_OR_RETURN(const auto resource, required_string(params, "resource"));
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
      HIERRO_ASSIGN_OR_RETURN(auto events, read_string_list(params, "events", true));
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
  auto& server = app.world().ensure_resource<RemoteServer>(&app.world());
  server.bind_world(app.world());
  register_core_methods(server);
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
  if (!this->config_.enabled) {
    return hierro::Ok();
  }
  auto* server = app.world().try_resource<RemoteServer>();
  if (!server) {
    return FailedPrecondition("RemotePlugin requires remote server initialization");
  }
  const auto path = resolve_socket_path(this->config_);
  HIERRO_RETURN_IF_ERROR(server->ipc().listen(path));
  log::info("ipc", "remote listening on {}", path);
  return hierro::Ok();
}

} // namespace hierro
