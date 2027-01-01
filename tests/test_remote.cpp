#include "hierro/ipc.hpp"
#include "hierro/core.hpp"

#include "check.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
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
  hierro::TypeRegistry registry;
  registry.register_component<RemoteMotion>("RemoteMotion");
  registry.register_component<RemoteTag>("RemoteTag");
  registry.register_resource<RemoteSettings>("RemoteSettings");

  test::check(
    registry.component_names()
      == std::vector<std::string> { "RemoteMotion", "RemoteTag" },
    "TypeRegistry exposes sorted component names"
  );
  test::check(
    registry.resource_names() == std::vector<std::string> { "RemoteSettings" },
    "TypeRegistry exposes resource names"
  );
  test::check(
    registry.find_component("RemoteMotion") != nullptr
      && registry.find_component("Missing") == nullptr
      && registry.find_resource("RemoteSettings") != nullptr,
    "TypeRegistry finds registered component/resource contracts"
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
      && std::find(names.begin(), names.end(), "world/save_scene") != names.end()
      && std::find(names.begin(), names.end(), "world/load_scene") != names.end()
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

hierro::Status run_remote_input_injection() {
  hierro::App app;
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .socket_path = "",
                                                              .enabled = false });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(remote != nullptr, "input injection test has RemoteServer");
  if (!remote) {
    return hierro::Ok();
  }
  auto& world = app.world();
  auto* input = &world.resource<hierro::Input>();

  const auto bad_key =
    remote->call("input/key", hierro::IpcJson { { "key", "NotAKey" }, { "state", "pressed" } });
  test::check(
    !bad_key && bad_key.error().code == hierro::Code::InvalidArgument,
    "input/key rejects unknown key names"
  );

  const auto key_press = remote->call(
    "input/key",
    hierro::IpcJson { { "key", "w" }, { "state", "pressed" }, { "repeat", true } }
  );
  auto& key_events = world.resource<hierro::Events<hierro::KeyEvent>>();
  test::check(
    key_press && (*key_press)["ok"].get<bool>() && key_events.current().size() == 1
      && key_events.current().front().key == hierro::Key::W
      && key_events.current().front().state == hierro::ButtonState::Pressed
      && key_events.current().front().repeat,
    "input/key resolves enum names case-insensitively and sends pressed events"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->pressed(hierro::Key::W) && input->just_pressed(hierro::Key::W),
    "input/key pressed event reaches Input on the frame it is sent"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->pressed(hierro::Key::W) && !input->just_pressed(hierro::Key::W),
    "held injected keys stay pressed without repeating just_pressed"
  );
  const auto key_release =
    remote->call("input/key", hierro::IpcJson { { "key", "W" }, { "state", "released" } });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    key_release && !input->pressed(hierro::Key::W) && input->just_released(hierro::Key::W),
    "input/key released event clears the key and reports just_released"
  );

  const auto shift_press = remote->call(
    "input/key",
    hierro::IpcJson { { "key", "left_shift" }, { "state", "pressed" } }
  );
  test::check(
    shift_press && key_events.current().size() == 1
      && key_events.current().front().key == hierro::Key::LeftShift,
    "input/key accepts underscored enum names such as left_shift"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->pressed(hierro::Key::LeftShift) && input->just_pressed(hierro::Key::LeftShift),
    "left_shift key reaches Input on the frame update"
  );
  const auto shift_release = remote->call(
    "input/key",
    hierro::IpcJson { { "key", "left-shift" }, { "state", "released" } }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    shift_release && !input->pressed(hierro::Key::LeftShift),
    "input/key accepts hyphenated enum names such as left-shift"
  );

  const auto key_tap =
    remote->call("input/key", hierro::IpcJson { { "key", "Space" }, { "state", "tap" } });
  test::check(
    key_tap && key_events.current().size() == 1
      && key_events.current().front().key == hierro::Key::Space
      && key_events.current().front().state == hierro::ButtonState::Pressed,
    "input/key tap sends a pressed event immediately"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->pressed(hierro::Key::Space) && input->just_pressed(hierro::Key::Space),
    "input/key tap is pressed for one full frame"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !input->pressed(hierro::Key::Space) && input->just_released(hierro::Key::Space),
    "input/key tap auto-releases on the next frame Stage::First"
  );

  const auto move_to =
    remote->call("input/mouse_move", hierro::IpcJson { { "x", 10.0 }, { "y", 20.0 } });
  auto& motions = world.resource<hierro::Events<hierro::MouseMotionEvent>>();
  test::check(
    move_to && motions.current().size() == 1 && motions.current().front().x == 10.f
      && motions.current().front().y == 20.f && motions.current().front().dx == 10.f
      && motions.current().front().dy == 20.f,
    "input/mouse_move derives deltas from the current input position"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->mouse_position() == glm::vec2(10.f, 20.f)
      && input->mouse_delta() == glm::vec2(10.f, 20.f),
    "absolute mouse motion updates position and frame delta"
  );
  const auto move_delta =
    remote->call("input/mouse_move", hierro::IpcJson { { "dx", 5.0 }, { "dy", -4.0 } });
  test::check(
    move_delta && motions.current().size() == 1 && motions.current().front().x == 15.f
      && motions.current().front().y == 16.f && motions.current().front().dx == 5.f
      && motions.current().front().dy == -4.f,
    "input/mouse_move derives absolute position from deltas"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->mouse_position() == glm::vec2(15.f, 16.f)
      && input->mouse_delta() == glm::vec2(5.f, -4.f),
    "relative mouse motion accumulates into Input"
  );
  const auto empty_move = remote->call("input/mouse_move", hierro::IpcJson {});
  test::check(
    !empty_move && empty_move.error().code == hierro::Code::InvalidArgument,
    "input/mouse_move requires position or delta fields"
  );

  const auto button_click = remote->call(
    "input/mouse_button",
    hierro::IpcJson {
      { "button", "right" },
      { "state", "click" },
      { "x", 100.0 },
      { "y", 50.0 },
    }
  );
  auto& button_events = world.resource<hierro::Events<hierro::MouseButtonEvent>>();
  test::check(
    button_click && motions.current().size() == 1 && motions.current().front().x == 100.f
      && motions.current().front().y == 50.f && motions.current().front().dx == 85.f
      && motions.current().front().dy == 34.f && button_events.current().size() == 1
      && button_events.current().front().button == hierro::MouseButton::Right
      && button_events.current().front().state == hierro::ButtonState::Pressed,
    "input/mouse_button emits motion before the button event"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->mouse_position() == glm::vec2(100.f, 50.f) && input->pressed(hierro::MouseButton::Right)
      && input->just_pressed(hierro::MouseButton::Right),
    "input/mouse_button click presses the button with coordinates"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !input->pressed(hierro::MouseButton::Right) && input->just_released(hierro::MouseButton::Right),
    "input/mouse_button click auto-releases on the next frame"
  );

  const auto scroll =
    remote->call("input/mouse_scroll", hierro::IpcJson { { "dx", 1.5 }, { "dy", -2.0 } });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    scroll && input->scroll_delta() == glm::vec2(1.5f, -2.f),
    "input/mouse_scroll delivers scroll deltas to Input"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->scroll_delta() == glm::vec2(0.f),
    "mouse scroll delta resets on the following frame"
  );

  const std::string utf8 = "A\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x9A\x80";
  auto& text_events = world.resource<hierro::Events<hierro::TextInputEvent>>();
  const auto text_result = remote->call("input/text", hierro::IpcJson { { "text", utf8 } });
  const std::vector<uint32_t> expected { 0x41u, 0xE9u, 0x4E2Du, 0x1F680u };
  bool text_events_match = text_result && text_events.current().size() == expected.size();
  if (text_events_match) {
    for (size_t i = 0; i < expected.size(); ++i) {
      text_events_match = text_events_match && text_events.current()[i].codepoint == expected[i];
    }
  }
  test::check(text_events_match, "input/text decodes multi-byte UTF-8 into Unicode codepoints");
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto text_inputs = input->text_inputs();
  test::check(
    text_inputs.size() == expected.size()
      && std::equal(text_inputs.begin(), text_inputs.end(), expected.begin()),
    "input/text codepoints reach Input::text_inputs"
  );

  auto& gamepad_events = world.resource<hierro::Events<hierro::GamepadEvent>>();
  const auto gamepad_press = remote->call(
    "input/gamepad",
    hierro::IpcJson {
      { "index", 0 },
      { "connected", true },
      { "name", "Test Pad" },
      { "buttons", hierro::IpcJson { { "south", true }, { "north", false } } },
      { "axes", hierro::IpcJson { { "left_x", 0.5 }, { "right_trigger", 1.0 } } },
    }
  );
  test::check(
    gamepad_press && gamepad_events.current().size() == 1
      && gamepad_events.current().front().index == 0
      && gamepad_events.current().front().state.connected
      && gamepad_events.current().front().state.name == "Test Pad"
      && gamepad_events.current().front().state.pressed(hierro::GamepadButton::South)
      && !gamepad_events.current().front().state.pressed(hierro::GamepadButton::North)
      && std::abs(
           gamepad_events.current().front().state.axis(hierro::GamepadAxis::LeftX, 0.f) - 0.5f
         )
        < 0.001f
      && std::abs(
           gamepad_events.current().front().state.axis(hierro::GamepadAxis::RightTrigger, 0.f)
           - 1.f
         )
        < 0.001f,
    "input/gamepad sends a GamepadEvent snapshot"
  );
  test::check(
    !input->gamepad(0).connected,
    "input/gamepad defers updating Input until the standard frame update"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->gamepad(0).connected && input->gamepad(0).name == "Test Pad"
      && input->gamepad(0).pressed(hierro::GamepadButton::South)
      && input->gamepad(0).was_just_pressed(hierro::GamepadButton::South)
      && !input->gamepad(0).pressed(hierro::GamepadButton::North)
      && std::abs(input->gamepad(0).axis(hierro::GamepadAxis::LeftX, 0.f) - 0.5f) < 0.001f
      && std::abs(input->gamepad(0).axis(hierro::GamepadAxis::RightTrigger, 0.f) - 1.f) < 0.001f,
    "GamepadEvent updates connection, buttons, axes, and just_pressed on frame update"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->gamepad(0).pressed(hierro::GamepadButton::South)
      && !input->gamepad(0).was_just_pressed(hierro::GamepadButton::South),
    "gamepad just_pressed clears after one frame"
  );

  const auto gamepad_patch_one = remote->call(
    "input/gamepad",
    hierro::IpcJson {
      { "index", 0 },
      { "connected", true },
      { "buttons", hierro::IpcJson { { "north", true } } },
    }
  );
  const auto gamepad_patch_two = remote->call(
    "input/gamepad",
    hierro::IpcJson {
      { "index", 0 },
      { "connected", true },
      { "buttons", hierro::IpcJson { { "east", true } } },
    }
  );
  test::check(
    gamepad_patch_one && gamepad_patch_two && gamepad_events.current().size() == 2
      && gamepad_events.current()[1].state.pressed(hierro::GamepadButton::South)
      && gamepad_events.current()[1].state.pressed(hierro::GamepadButton::North)
      && gamepad_events.current()[1].state.pressed(hierro::GamepadButton::East),
    "multiple input/gamepad patches in one frame inherit the latest pending snapshot"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    input->gamepad(0).pressed(hierro::GamepadButton::South)
      && input->gamepad(0).pressed(hierro::GamepadButton::North)
      && input->gamepad(0).pressed(hierro::GamepadButton::East)
      && !input->gamepad(0).was_just_pressed(hierro::GamepadButton::South)
      && input->gamepad(0).was_just_pressed(hierro::GamepadButton::North)
      && input->gamepad(0).was_just_pressed(hierro::GamepadButton::East),
    "same-frame GamepadEvents preserve just_pressed edges"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !input->gamepad(0).was_just_pressed(hierro::GamepadButton::North)
      && !input->gamepad(0).was_just_pressed(hierro::GamepadButton::East),
    "same-frame gamepad just_pressed clears on the following frame"
  );

  const auto drop_result = remote->call(
    "input/file_drop",
    hierro::IpcJson {
      { "paths", hierro::IpcJson { "one.gltf", "two.wav" } },
    }
  );
  auto& drop_events = world.resource<hierro::Events<hierro::FileDropEvent>>();
  test::check(
    drop_result && drop_events.current().size() == 1
      && drop_events.current().front().paths.size() == 2
      && drop_events.current().front().paths[0] == "one.gltf"
      && drop_events.current().front().paths[1] == "two.wav",
    "input/file_drop sends FileDropEvent paths"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    drop_events.previous().size() == 1 && drop_events.current().empty(),
    "FileDropEvent injection feeds InputPlugin frame consumption"
  );

  const std::string clipboard_text = "hello \xE4\xB8\xAD";
  const auto clipboard_write =
    remote->call("input/clipboard", hierro::IpcJson { { "text", clipboard_text } });
  const auto clipboard_read = remote->call("input/clipboard", hierro::IpcJson {});
  test::check(
    clipboard_write && (*clipboard_write)["text"].get<std::string>() == clipboard_text
      && clipboard_read && (*clipboard_read)["text"].get<std::string>() == clipboard_text
      && world.resource<hierro::Clipboard>().read() == clipboard_text,
    "input/clipboard reads and writes the Clipboard resource"
  );
  return hierro::Ok();
}

hierro::Status run_remote_shared_type_registry() {
  hierro::App app;
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .enabled = false });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  auto* types = app.world().try_resource<hierro::TypeRegistry>();
  test::check(
    remote != nullptr && types != nullptr && &remote->registry() == types,
    "RemoteServer uses the World TypeRegistry resource"
  );
  if (!remote || !types) {
    return hierro::Ok();
  }
  types->register_component<RemoteMotion>("DirectMotion");
  const auto spawned = remote->call(
    "world/spawn",
    hierro::IpcJson {
      { "components",
        hierro::IpcJson {
          { "DirectMotion", hierro::IpcJson { { "speed", 3.5 } } },
        } },
    }
  );
  const auto query = remote->call(
    "world/query",
    hierro::IpcJson {
      { "with", hierro::IpcJson { "DirectMotion" } },
      { "components", hierro::IpcJson { "DirectMotion" } },
    }
  );
  test::check(
    spawned && query && query->is_array()
      && query->get<hierro::IpcJson::array_t>().size() == 1
      && query->get<hierro::IpcJson::array_t>().front()["components"]["DirectMotion"]["speed"]
           .get<double>()
        == 3.5,
    "components registered directly on TypeRegistry are visible through RemoteServer queries"
  );
  remote->register_component<RemoteTag>("RemoteTag");
  test::check(
    types->find_component("RemoteTag") != nullptr,
    "RemoteServer::register_component writes through to the shared TypeRegistry"
  );
  return hierro::Ok();
}

hierro::Status run_remote_scene_io() {
  const auto path =
    "/tmp/hierro-remote-scene-" + std::to_string(::getpid()) + ".json";
  std::error_code error;
  std::filesystem::remove(path, error);
  {
    hierro::App app;
    app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .enabled = false });
    HIERRO_RETURN_IF_ERROR(app.finish());
    auto* remote = app.world().try_resource<hierro::RemoteServer>();
    test::check(remote != nullptr, "world/save_scene test has RemoteServer");
    if (!remote) {
      return hierro::Ok();
    }
    auto& world = app.world();
    auto& types = world.ensure_resource<hierro::TypeRegistry>();
    types.register_component<RemoteMotion>("RemoteMotion");
    types.register_component<RemoteTag>("RemoteTag");
    const auto root = world.spawn();
    world.emplace<RemoteMotion>(root, RemoteMotion { 1.5f, true });
    const auto child = world.spawn();
    world.emplace<RemoteTag>(child, RemoteTag { 7 });
    world.set_parent(child, root);

    const auto saved = remote->call("world/save_scene", hierro::IpcJson {});
    bool saved_shape = saved && saved->is_object()
      && (*saved)["scene"].is_object()
      && (*saved)["scene"]["version"].is_number()
      && (*saved)["scene"]["version"].get<double>() == 1.0
      && (*saved)["scene"]["entities"].is_array()
      && (*saved)["scene"]["entities"].get<hierro::IpcJson::array_t>().size() == 2;
    test::check(saved_shape, "world/save_scene returns an inline scene document");
    if (!saved_shape) {
      return hierro::Ok();
    }
    const auto loaded = remote->call(
      "world/load_scene",
      hierro::IpcJson { { "scene", (*saved)["scene"] } }
    );
    bool loaded_shape = loaded && (*loaded)["ok"].get<bool>()
      && (*loaded)["entities"].is_array()
      && (*loaded)["entities"].get<hierro::IpcJson::array_t>().size() == 2;
    test::check(loaded_shape, "world/load_scene instantiates inline scene entities");
    if (loaded_shape) {
      const auto& ids = (*loaded)["entities"].get<hierro::IpcJson::array_t>();
      const auto loaded_root =
        static_cast<entt::entity>(static_cast<uint32_t>(ids[0].get<double>()));
      const auto loaded_child =
        static_cast<entt::entity>(static_cast<uint32_t>(ids[1].get<double>()));
      test::check(
        world.valid(loaded_root) && world.valid(loaded_child)
          && std::abs(world.get<RemoteMotion>(loaded_root).speed - 1.5f) < 0.001f
          && world.get<RemoteTag>(loaded_child).level == 7
          && world.registry().try_get<hierro::Parent>(loaded_child) != nullptr
          && world.registry().get<hierro::Parent>(loaded_child).entity == loaded_root,
        "world/load_scene restores components and parent hierarchy"
      );
    }

    const auto saved_file = remote->call(
      "world/save_scene",
      hierro::IpcJson { { "path", path } }
    );
    test::check(
      saved_file && (*saved_file)["ok"].get<bool>() && std::filesystem::exists(path),
      "world/save_scene writes a scene file when path is provided"
    );
    const auto loaded_file = remote->call(
      "world/load_scene",
      hierro::IpcJson { { "path", path } }
    );
    test::check(
      loaded_file && (*loaded_file)["ok"].get<bool>()
        && (*loaded_file)["entities"].is_array()
        && (*loaded_file)["entities"].get<hierro::IpcJson::array_t>().size() == 4,
      "world/load_scene loads scene entities from a file"
    );
  }
  std::filesystem::remove(path, error);
  return hierro::Ok();
}

hierro::Status run_remote_time_state() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>();
  app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .socket_path = "",
                                                              .enabled = false });
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto* remote = app.world().try_resource<hierro::RemoteServer>();
  test::check(remote != nullptr, "app/time test has RemoteServer");
  if (!remote) {
    return hierro::Ok();
  }
  auto* time = &app.world().resource<hierro::Time>();
  const auto initial = remote->call("app/time");
  test::check(
    initial && (*initial)["paused"].is_boolean() && !(*initial)["paused"].get<bool>()
      && (*initial)["time_scale"].get<double>() == 1.0 && (*initial)["fixed_delta"].is_null()
      && (*initial)["frame_count"].is_number() && (*initial)["elapsed_seconds"].is_number()
      && (*initial)["delta_seconds"].is_number(),
    "app/time returns the complete Time state"
  );
  const auto updated = remote->call(
    "app/time",
    hierro::IpcJson {
      { "paused", true },
      { "time_scale", 0.5 },
      { "fixed_delta", 0.02 },
    }
  );
  test::check(
    updated && (*updated)["paused"].get<bool>()
      && std::abs((*updated)["time_scale"].get<double>() - 0.5) < 1e-6
      && std::abs((*updated)["fixed_delta"].get<double>() - 0.02) < 1e-6 && time->paused
      && std::abs(time->time_scale - 0.5f) < 1e-6f && time->fixed_delta.has_value()
      && std::abs(*time->fixed_delta - 0.02f) < 1e-6f,
    "app/time updates paused, time_scale, and fixed_delta"
  );
  const auto reset =
    remote->call("app/time", hierro::IpcJson { { "fixed_delta", hierro::IpcJson(nullptr) } });
  test::check(
    reset && (*reset)["paused"].get<bool>()
      && std::abs((*reset)["time_scale"].get<double>() - 0.5) < 1e-6
      && (*reset)["fixed_delta"].is_null() && !time->fixed_delta.has_value() && time->paused,
    "app/time null fixed_delta resets to free-running time"
  );
  const auto invalid_scale = remote->call("app/time", hierro::IpcJson { { "time_scale", -1.0 } });
  const auto invalid_delta = remote->call("app/time", hierro::IpcJson { { "fixed_delta", 0.0 } });
  test::check(
    !invalid_scale && invalid_scale.error().code == hierro::Code::InvalidArgument && !invalid_delta
      && invalid_delta.error().code == hierro::Code::InvalidArgument
      && std::abs(time->time_scale - 0.5f) < 1e-6f && !time->fixed_delta.has_value(),
    "app/time rejects invalid values without mutating Time"
  );
  const auto fixed_run = remote->call(
    "app/time",
    hierro::IpcJson {
      { "paused", false },
      { "time_scale", 1.0 },
      { "fixed_delta", 0.02 },
    }
  );
  const double elapsed_before = time->elapsed_seconds;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    fixed_run && std::abs((time->elapsed_seconds - elapsed_before) - 0.02) < 1e-4,
    "TimePlugin honors runtime Time::fixed_delta updates"
  );
  return hierro::Ok();
}

hierro::Status run_remote_time_step_async() {
  const auto path = "/tmp/hierro-remote-step-" + std::to_string(::getpid()) + ".sock";
  std::error_code error;
  std::filesystem::remove(path, error);
  {
    std::atomic<bool> slow_frames { false };
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>();
    app.add_plugin<hierro::RemotePlugin>(hierro::RemoteConfig { .socket_path = path,
                                                                .enabled = true });
    app.add_system(hierro::Stage::Update, [&slow_frames](hierro::World&) -> hierro::Status {
      if (slow_frames.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return hierro::Ok();
    });
    HIERRO_RETURN_IF_ERROR(app.finish());
    auto* time = &app.world().resource<hierro::Time>();
    time->paused = true;
    time->time_scale = 1.f;
    time->fixed_delta = 0.05f;
    const double baseline_elapsed = time->elapsed_seconds;

    const auto call_with_frames =
      [&](const hierro::IpcJson& params) -> hierro::StatusOr<hierro::IpcJson> {
      std::optional<hierro::StatusOr<hierro::IpcJson>> reply;
      std::atomic<bool> done { false };
      std::mutex mutex;
      std::thread client_thread([&] {
        auto client = hierro::IpcClient::connect(path);
        hierro::StatusOr<hierro::IpcJson> result = client
          ? client->call("app/step", params)
          : hierro::StatusOr<hierro::IpcJson>(std::unexpected(client.error()));
        {
          std::lock_guard lock(mutex);
          reply = std::move(result);
        }
        done.store(true);
      });
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      bool frame_error = false;
      hierro::Error error_value {};
      while (!done.load() && std::chrono::steady_clock::now() < deadline) {
        auto status = app.schedule().run_frame(app.world());
        if (!status) {
          frame_error = true;
          error_value = status.error();
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      client_thread.join();
      if (frame_error) {
        return std::unexpected(error_value);
      }
      if (!reply) {
        return hierro::DeadlineExceeded("app/step test timed out waiting for reply");
      }
      return std::move(*reply);
    };

    const auto invalid_frames = call_with_frames(hierro::IpcJson { { "frames", 0 } });
    test::check(
      !invalid_frames && invalid_frames.error().message.find("frames") != std::string::npos,
      "app/step async handler rejects zero frames"
    );
    const auto invalid_dt = call_with_frames(hierro::IpcJson { { "frames", 1 }, { "dt", 0.0 } });
    test::check(
      !invalid_dt && invalid_dt.error().message.find("dt") != std::string::npos,
      "app/step async handler rejects non-positive dt"
    );

    const auto reply = call_with_frames(hierro::IpcJson { { "frames", 5 }, { "dt", 0.016 } });
    const bool reply_ok = reply && reply->is_object();
    test::check(
      reply_ok && (*reply)["ok"].get<bool>() && (*reply)["frames"].get<double>() == 5.0
        && (*reply)["frame_count"].is_number(),
      "app/step replies with ok, frames, and frame_count"
    );
    const double expected_elapsed = baseline_elapsed + 5.0 * 0.016;
    test::check(
      reply_ok && std::abs((*reply)["elapsed_seconds"].get<double>() - expected_elapsed) < 1e-4,
      "app/step advances exact time for N frames with temporary dt"
    );
    test::check(
      time->paused && time->fixed_delta.has_value() && std::abs(*time->fixed_delta - 0.05f) < 1e-6f
        && std::abs(time->elapsed_seconds - expected_elapsed) < 1e-4,
      "app/step restores fixed_delta and leaves Time paused after completion"
    );

    slow_frames.store(true);
    time->paused = true;
    time->fixed_delta = 0.05f;
    std::optional<hierro::StatusOr<hierro::IpcJson>> first_reply;
    std::optional<hierro::StatusOr<hierro::IpcJson>> second_reply;
    std::atomic<bool> first_done { false };
    std::atomic<bool> second_done { false };
    std::mutex first_mutex;
    std::mutex second_mutex;
    std::thread first_client([&] {
      auto client = hierro::IpcClient::connect(path);
      client->set_timeout(10000);
      auto result = client->call("app/step", hierro::IpcJson { { "frames", 30 }, { "dt", 0.01 } });
      {
        std::lock_guard lock(first_mutex);
        first_reply = std::move(result);
      }
      first_done.store(true);
    });
    std::thread second_client([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      auto client = hierro::IpcClient::connect(path);
      client->set_timeout(10000);
      auto result = client->call("app/step", hierro::IpcJson { { "frames", 1 }, { "dt", 0.01 } });
      {
        std::lock_guard lock(second_mutex);
        second_reply = std::move(result);
      }
      second_done.store(true);
    });
    const auto concurrent_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!(first_done.load() && second_done.load())
           && std::chrono::steady_clock::now() < concurrent_deadline) {
      if (auto status = app.schedule().run_frame(app.world()); !status) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    first_client.join();
    second_client.join();
    slow_frames.store(false);
    test::check(
      first_reply && first_reply->has_value() && (**first_reply)["ok"].get<bool>()
        && (**first_reply)["frames"].get<double>() == 30.0,
      "app/step completes while a concurrent request is rejected"
    );
    test::check(
      second_reply && !second_reply->has_value()
        && second_reply->error().code == hierro::Code::FailedPrecondition
        && second_reply->error().message.find("already in progress") != std::string::npos,
      "app/step rejects a concurrent request with FailedPrecondition"
    );
    HIERRO_RETURN_IF_ERROR(app.shutdown());
  }
  test::check(!std::filesystem::exists(path), "app/step test shutdown removes the socket file");
  std::filesystem::remove(path, error);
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
  HIERRO_EXIT_IF_ERROR(run_remote_input_injection());
  HIERRO_EXIT_IF_ERROR(run_remote_shared_type_registry());
  HIERRO_EXIT_IF_ERROR(run_remote_scene_io());
  HIERRO_EXIT_IF_ERROR(run_remote_time_state());
  HIERRO_EXIT_IF_ERROR(run_remote_time_step_async());
  HIERRO_EXIT_IF_ERROR(run_remote_plugin_end_to_end());
  return 0;
}
