#include "hierro/ipc.hpp"
#include "hierro/core.hpp"

#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace remote_test {

struct RemoteMotion {
  float speed = 1.f;
  bool enabled = true;
};

struct RemoteTag {
  int level = 0;
};

struct RemoteSettings {
  int count = 0;
  float gain = 1.f;
};

} // namespace remote_test

namespace {

using remote_test::RemoteMotion;
using remote_test::RemoteSettings;
using remote_test::RemoteTag;

hierro::Status run_remote_registry_memory() {
  hierro::World world;
  hierro::RemoteRegistry registry;
  registry.register_component<RemoteMotion>("RemoteMotion");
  registry.register_component<RemoteTag>("RemoteTag");
  registry.register_resource<RemoteSettings>("RemoteSettings");

  test::check(
    registry.component_names()
      == std::vector<std::string> { "RemoteMotion", "RemoteTag" },
    "RemoteRegistry exposes sorted component names"
  );
  test::check(
    registry.resource_names() == std::vector<std::string> { "RemoteSettings" },
    "RemoteRegistry exposes resource names"
  );
  test::check(
    registry.find_component("RemoteMotion") != nullptr
      && registry.find_component("Missing") == nullptr
      && registry.find_resource("RemoteSettings") != nullptr,
    "RemoteRegistry finds registered component/resource contracts"
  );

  const auto entity = world.spawn();
  auto* motion = registry.find_component("RemoteMotion");
  test::check(
    motion != nullptr && !motion->has(world, entity),
    "registered component reports absence before insertion"
  );
  if (!motion) {
    return hierro::Ok();
  }
  const auto missing_component = motion->get(world, entity);
  test::check(
    !missing_component && missing_component.error().code == hierro::Code::NotFound,
    "reading a missing component returns NotFound"
  );

  const auto inserted = motion->insert_or_patch(
    world,
    entity,
    hierro::IpcJson { { "speed", 4.5 }, { "enabled", false } }
  );
  test::check(
    inserted && world.registry().all_of<RemoteMotion>(entity)
      && std::abs(world.get<RemoteMotion>(entity).speed - 4.5f) < 0.001f
      && !world.get<RemoteMotion>(entity).enabled,
    "insert_or_patch creates a missing component from defaults and applies the patch"
  );
  const auto patched = motion->insert_or_patch(
    world,
    entity,
    hierro::IpcJson { { "enabled", true } }
  );
  test::check(
    patched && std::abs(world.get<RemoteMotion>(entity).speed - 4.5f) < 0.001f
      && world.get<RemoteMotion>(entity).enabled,
    "insert_or_patch patches only provided fields on an existing component"
  );
  const auto failed_component_patch = motion->insert_or_patch(
    world,
    entity,
    hierro::IpcJson { { "speed", 9.5 }, { "enabled", "not-a-bool" } }
  );
  test::check(
    !failed_component_patch
      && failed_component_patch.error().code == hierro::Code::InvalidArgument
      && std::abs(world.get<RemoteMotion>(entity).speed - 4.5f) < 0.001f
      && world.get<RemoteMotion>(entity).enabled,
    "failed component patch is atomic and leaves the existing component untouched"
  );
  const auto fetched = motion->get(world, entity);
  test::check(
    fetched && (*fetched)["speed"].get<double>() == 4.5
      && (*fetched)["enabled"].get<bool>(),
    "component serialization round-trips patched fields"
  );
  test::check(
    motion->remove(world, entity) && !world.registry().all_of<RemoteMotion>(entity),
    "component remove deletes the component once"
  );
  test::check(
    !motion->remove(world, entity),
    "component remove reports false when the component is absent"
  );

  auto* settings = registry.find_resource("RemoteSettings");
  test::check(
    settings != nullptr && !settings->has(world),
    "registered resource reports absence before registration in the world"
  );
  if (!settings) {
    return hierro::Ok();
  }
  const auto missing_resource = settings->get(world);
  test::check(
    !missing_resource && missing_resource.error().code == hierro::Code::NotFound,
    "reading a missing resource returns NotFound"
  );
  const auto resource_created = settings->set_or_patch(
    world,
    hierro::IpcJson { { "count", 7 }, { "gain", 1.25 } }
  );
  test::check(
    resource_created && world.has_resource<RemoteSettings>()
      && world.resource<RemoteSettings>().count == 7
      && std::abs(world.resource<RemoteSettings>().gain - 1.25f) < 0.001f,
    "resource set_or_patch creates a missing resource"
  );
  const auto resource_patched = settings->set_or_patch(
    world,
    hierro::IpcJson { { "gain", 2.5 } }
  );
  test::check(
    resource_patched && world.resource<RemoteSettings>().count == 7
      && std::abs(world.resource<RemoteSettings>().gain - 2.5f) < 0.001f,
    "resource set_or_patch preserves fields omitted from the patch"
  );
  const auto failed_resource_patch = settings->set_or_patch(
    world,
    hierro::IpcJson { { "count", 99 }, { "gain", "not-a-float" } }
  );
  test::check(
    !failed_resource_patch
      && failed_resource_patch.error().code == hierro::Code::InvalidArgument
      && world.resource<RemoteSettings>().count == 7
      && std::abs(world.resource<RemoteSettings>().gain - 2.5f) < 0.001f,
    "failed resource patch is atomic and leaves the existing resource untouched"
  );
  const auto resource_json = settings->get(world);
  test::check(
    resource_json && (*resource_json)["count"].get<double>() == 7.0
      && (*resource_json)["gain"].get<double>() == 2.5,
    "resource serialization exposes patched fields"
  );
  return hierro::Ok();
}

hierro::Status run_remote_core_methods_memory() {
  hierro::App app;
  app.add_plugin<hierro::RemotePlugin>(
    hierro::RemoteConfig { .socket_path = "", .enabled = false }
  );
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(remote != nullptr, "RemotePlugin publishes RemoteServer resource");
  if (!remote) {
    return hierro::Ok();
  }
  remote->register_component<RemoteMotion>("RemoteMotion");
  remote->register_component<RemoteTag>("RemoteTag");
  remote->register_resource<RemoteSettings>("RemoteSettings");

  const auto methods = remote->call("hierro/methods");
  bool methods_sorted = false;
  bool has_core_methods = false;
  if (methods && methods->is_array()) {
    const auto& array = methods->get<hierro::IpcJson::array_t>();
    std::vector<std::string> names;
    names.reserve(array.size());
    for (const auto& value : array) {
      if (value.is_string()) {
        names.push_back(value.get<std::string>());
      }
    }
    methods_sorted = std::is_sorted(names.begin(), names.end());
    has_core_methods = std::find(names.begin(), names.end(), "hierro/methods") != names.end()
      && std::find(names.begin(), names.end(), "world/list") != names.end()
      && std::find(names.begin(), names.end(), "world/query") != names.end()
      && std::find(names.begin(), names.end(), "world/get") != names.end()
      && std::find(names.begin(), names.end(), "world/insert") != names.end()
      && std::find(names.begin(), names.end(), "world/remove") != names.end()
      && std::find(names.begin(), names.end(), "world/spawn") != names.end()
      && std::find(names.begin(), names.end(), "world/despawn") != names.end()
      && std::find(names.begin(), names.end(), "world/resource/get") != names.end()
      && std::find(names.begin(), names.end(), "world/resource/set") != names.end()
      && std::find(names.begin(), names.end(), "world/subscribe") != names.end()
      && std::find(names.begin(), names.end(), "app/quit") != names.end();
  }
  test::check(methods_sorted, "hierro/methods returns sorted method names");
  test::check(has_core_methods, "hierro/methods includes all BRP core methods");

  const auto spawn = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "RemoteMotion", hierro::IpcJson { { "speed", 2.0 } } },
        } },
    }
  );
  bool spawned = spawn && spawn->is_object() && (*spawn)["entity"].is_number();
  const auto first_id = spawned
    ? static_cast<uint32_t>((*spawn)["entity"].get<double>())
    : 0u;
  test::check(spawned, "world/spawn creates an entity with requested components");
  if (!spawned) {
    return hierro::Ok();
  }
  const auto first = static_cast<entt::entity>(first_id);
  test::check(
    app.world().valid(first) && app.world().registry().all_of<RemoteMotion>(first)
      && std::abs(app.world().get<RemoteMotion>(first).speed - 2.0f) < 0.001f,
    "world/spawn installs component data into the World"
  );

  const auto spawn_second = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "RemoteTag", hierro::IpcJson { { "level", 3 } } },
        } },
    }
  );
  const auto second_id = spawn_second
    ? static_cast<uint32_t>((*spawn_second)["entity"].get<double>())
    : 0u;
  const auto second = static_cast<entt::entity>(second_id);
  test::check(
    spawn_second && app.world().valid(second),
    "world/spawn creates a second entity"
  );

  const auto insert = remote->call(
    "world/insert",
    hierro::IpcJson {
      { "entity", hierro::IpcJson(second_id) },
      { "component", hierro::IpcJson("RemoteMotion") },
      { "value", hierro::IpcJson { { "enabled", false } } },
    }
  );
  test::check(
    insert && app.world().registry().all_of<RemoteMotion>(second)
      && !app.world().get<RemoteMotion>(second).enabled
      && std::abs(app.world().get<RemoteMotion>(second).speed - 1.0f) < 0.001f,
    "world/insert patches an existing component or creates it from defaults"
  );

  const auto query = remote->call(
    "world/query",
    hierro::IpcJson {
      { "with", hierro::IpcJson { "RemoteMotion" } },
      { "without", hierro::IpcJson { "RemoteTag" } },
      { "components", hierro::IpcJson { "RemoteMotion" } },
    }
  );
  bool query_ok = query && query->is_array()
    && query->get<hierro::IpcJson::array_t>().size() == 1;
  if (query_ok) {
    const auto& entry = query->get<hierro::IpcJson::array_t>().front();
    query_ok = entry["entity"].get<double>() == double(first_id)
      && entry["components"]["RemoteMotion"]["speed"].get<double>() == 2.0;
  }
  test::check(
    query_ok,
    "world/query filters by with/without and serializes requested components"
  );

  const auto query_all = remote->call(
    "world/query",
    hierro::IpcJson {
      { "with", hierro::IpcJson { "RemoteMotion" } },
      { "components", hierro::IpcJson { "RemoteMotion", "RemoteTag" } },
    }
  );
  test::check(
    query_all && query_all->is_array()
      && query_all->get<hierro::IpcJson::array_t>().size() == 2,
    "world/query returns every entity satisfying the with filter"
  );

  const auto get = remote->call(
    "world/get",
    hierro::IpcJson {
      { "entity", hierro::IpcJson(first_id) },
      { "components", hierro::IpcJson { "RemoteMotion" } },
    }
  );
  test::check(
    get && (*get)["entity"].get<double>() == double(first_id)
      && (*get)["components"]["RemoteMotion"]["speed"].get<double>() == 2.0,
    "world/get returns requested component data"
  );

  const auto list = remote->call(
    "world/list",
    hierro::IpcJson { { "entities", true } }
  );
  test::check(
    list && (*list)["entity_count"].get<double>() == 2.0
      && (*list)["entities"].is_array()
      && (*list)["entities"].get<hierro::IpcJson::array_t>().size() == 2,
    "world/list reports entity count and optional active entity ids"
  );

  const auto missing_resource = remote->call(
    "world/resource/get",
    hierro::IpcJson { { "resource", hierro::IpcJson("RemoteSettings") } }
  );
  test::check(
    !missing_resource && missing_resource.error().code == hierro::Code::NotFound,
    "world/resource/get reports a missing resource"
  );
  const auto set_resource = remote->call(
    "world/resource/set",
    hierro::IpcJson {
      { "resource", hierro::IpcJson("RemoteSettings") },
      { "value", hierro::IpcJson { { "count", 11 }, { "gain", 0.5 } } },
    }
  );
  const auto patch_resource = remote->call(
    "world/resource/set",
    hierro::IpcJson {
      { "resource", hierro::IpcJson("RemoteSettings") },
      { "value", hierro::IpcJson { { "count", 12 } } },
    }
  );
  const auto resource_get = remote->call(
    "world/resource/get",
    hierro::IpcJson { { "resource", hierro::IpcJson("RemoteSettings") } }
  );
  test::check(
    set_resource && patch_resource && resource_get
      && (*resource_get)["value"]["count"].get<double>() == 12.0
      && (*resource_get)["value"]["gain"].get<double>() == 0.5,
    "world/resource/set patches resources and world/resource/get reads them"
  );

  const auto remove = remote->call(
    "world/remove",
    hierro::IpcJson {
      { "entity", hierro::IpcJson(second_id) },
      { "component", hierro::IpcJson("RemoteTag") },
    }
  );
  test::check(
    remove && (*remove)["removed"].get<bool>()
      && !app.world().registry().all_of<RemoteTag>(second),
    "world/remove removes a component"
  );

  const auto despawn = remote->call(
    "world/despawn",
    hierro::IpcJson { { "entity", hierro::IpcJson(first_id) } }
  );
  test::check(
    despawn && (*despawn)["despawned"].get<bool>() && !app.world().valid(first),
    "world/despawn destroys an entity"
  );
  const auto remove_dead = remote->call(
    "world/remove",
    hierro::IpcJson {
      { "entity", hierro::IpcJson(first_id) },
      { "component", hierro::IpcJson("RemoteMotion") },
    }
  );
  test::check(
    !remove_dead && remove_dead.error().code == hierro::Code::NotFound,
    "world/remove rejects a despawned entity with NotFound"
  );
  const auto quit = remote->call("app/quit");
  const auto* exits = app.world().try_resource<hierro::Events<hierro::AppExit>>();
  test::check(
    quit && (*quit)["ok"].get<bool>() && exits && !exits->empty(),
    "app/quit sends AppExit"
  );
  return hierro::Ok();
}

hierro::Status run_remote_plugin_end_to_end() {
  const auto path = "/tmp/hierro-remote-test-" + std::to_string(::getpid()) + ".sock";
  std::error_code error;
  std::filesystem::remove(path, error);
  {
    hierro::App app;
    app.add_plugin<hierro::RemotePlugin>(
      hierro::RemoteConfig { .socket_path = path, .enabled = true }
    );
    HIERRO_RETURN_IF_ERROR(app.finish());
    auto* remote = app.world().try_resource<hierro::RemoteServer>();
    test::check(
      remote != nullptr && remote->ipc().path() == path,
      "RemotePlugin::finish listens on the configured socket"
    );
    if (!remote) {
      return hierro::Ok();
    }
    remote->register_component<RemoteMotion>("RemoteMotion");
    remote->register_resource<RemoteSettings>("RemoteSettings");

    std::atomic<bool> stop { false };
    std::thread driver([&app, &stop] {
      while (!stop.load()) {
        (void)app.schedule().run_stage(hierro::Stage::First, app.world());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    });
    auto client = hierro::IpcClient::connect(path);
    test::check(client.has_value(), "IpcClient connects to RemotePlugin socket");
    if (!client) {
      stop.store(true);
      driver.join();
      return std::unexpected(client.error());
    }

    const auto methods = client->call("hierro/methods");
    bool has_world_spawn = false;
    if (methods && methods->is_array()) {
      for (const auto& value : methods->get<hierro::IpcJson::array_t>()) {
        if (value.is_string() && value.get<std::string>() == "world/spawn") {
          has_world_spawn = true;
        }
      }
    }
    test::check(
      methods && has_world_spawn,
      "end-to-end hierro/methods includes core world methods"
    );

    const auto spawn = client->call(
      "world/spawn",
      hierro::IpcJson {
        { "components",
          hierro::IpcJson {
            { "RemoteMotion", hierro::IpcJson { { "speed", 3.0 } } },
          } },
      }
    );
    test::check(
      spawn && spawn->is_object() && (*spawn)["entity"].is_number(),
      "end-to-end world/spawn returns an entity id"
    );
    const auto query = client->call(
      "world/query",
      hierro::IpcJson {
        { "with", hierro::IpcJson { "RemoteMotion" } },
        { "components", hierro::IpcJson { "RemoteMotion" } },
      }
    );
    test::check(
      query && query->is_array()
        && query->get<hierro::IpcJson::array_t>().size() == 1
        && query->get<hierro::IpcJson::array_t>().front()["components"]["RemoteMotion"]
             ["speed"]
               .get<double>()
          == 3.0,
      "end-to-end world/query returns spawned component data"
    );

    const auto set_resource = client->call(
      "world/resource/set",
      hierro::IpcJson {
        { "resource", hierro::IpcJson("RemoteSettings") },
        { "value", hierro::IpcJson { { "count", 21 } } },
      }
    );
    const auto get_resource = client->call(
      "world/resource/get",
      hierro::IpcJson { { "resource", hierro::IpcJson("RemoteSettings") } }
    );
    test::check(
      set_resource && get_resource
        && (*get_resource)["value"]["count"].get<double>() == 21.0,
      "end-to-end world/resource/set and get round-trip"
    );

    const auto subscribe = client->call(
      "world/subscribe",
      hierro::IpcJson { { "events", hierro::IpcJson { "test.event" } } }
    );
    test::check(
      subscribe && (*subscribe)["subscribed"].is_array(),
      "end-to-end world/subscribe registers event subscriptions"
    );
    remote->publish_event("test.event", hierro::IpcJson { { "value", 9 } });
    const auto event = client->read_event();
    test::check(
      event && (*event)["event"].get<std::string>() == "test.event"
        && (*event)["data"]["value"].get<double>() == 9.0,
      "end-to-end publish_event reaches subscribed clients"
    );

    stop.store(true);
    driver.join();
    client->close();
    HIERRO_RETURN_IF_ERROR(app.shutdown());
  }
  test::check(
    !std::filesystem::exists(path),
    "RemotePlugin shutdown removes the socket file"
  );
  std::filesystem::remove(path, error);
  return hierro::Ok();
}

} // namespace

int suite_remote() {
  HIERRO_EXIT_IF_ERROR(run_remote_registry_memory());
  HIERRO_EXIT_IF_ERROR(run_remote_core_methods_memory());
  HIERRO_EXIT_IF_ERROR(run_remote_plugin_end_to_end());
  return 0;
}
