#include "hierro/ipc/input_remote.hpp"

#include "hierro/core/app.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/input.hpp"
#include "hierro/ipc/json_helpers.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hierro {
namespace {

  template<typename T>
  struct NamedValue {
    std::string_view name;
    T value;
  };

  constexpr std::array<NamedValue<Key>, 69> kKeyNames { {
    { "unknown", Key::Unknown },
    { "a", Key::A },
    { "b", Key::B },
    { "c", Key::C },
    { "d", Key::D },
    { "e", Key::E },
    { "f", Key::F },
    { "g", Key::G },
    { "h", Key::H },
    { "i", Key::I },
    { "j", Key::J },
    { "k", Key::K },
    { "l", Key::L },
    { "m", Key::M },
    { "n", Key::N },
    { "o", Key::O },
    { "p", Key::P },
    { "q", Key::Q },
    { "r", Key::R },
    { "s", Key::S },
    { "t", Key::T },
    { "u", Key::U },
    { "v", Key::V },
    { "w", Key::W },
    { "x", Key::X },
    { "y", Key::Y },
    { "z", Key::Z },
    { "num0", Key::Num0 },
    { "num1", Key::Num1 },
    { "num2", Key::Num2 },
    { "num3", Key::Num3 },
    { "num4", Key::Num4 },
    { "num5", Key::Num5 },
    { "num6", Key::Num6 },
    { "num7", Key::Num7 },
    { "num8", Key::Num8 },
    { "num9", Key::Num9 },
    { "space", Key::Space },
    { "escape", Key::Escape },
    { "enter", Key::Enter },
    { "tab", Key::Tab },
    { "backspace", Key::Backspace },
    { "delete", Key::Delete },
    { "home", Key::Home },
    { "end", Key::End },
    { "leftshift", Key::LeftShift },
    { "rightshift", Key::RightShift },
    { "leftcontrol", Key::LeftControl },
    { "rightcontrol", Key::RightControl },
    { "leftalt", Key::LeftAlt },
    { "rightalt", Key::RightAlt },
    { "leftsuper", Key::LeftSuper },
    { "rightsuper", Key::RightSuper },
    { "up", Key::Up },
    { "down", Key::Down },
    { "left", Key::Left },
    { "right", Key::Right },
    { "f1", Key::F1 },
    { "f2", Key::F2 },
    { "f3", Key::F3 },
    { "f4", Key::F4 },
    { "f5", Key::F5 },
    { "f6", Key::F6 },
    { "f7", Key::F7 },
    { "f8", Key::F8 },
    { "f9", Key::F9 },
    { "f10", Key::F10 },
    { "f11", Key::F11 },
    { "f12", Key::F12 },
  } };

  constexpr std::array<NamedValue<MouseButton>, 4> kMouseButtons { {
    { "left", MouseButton::Left },
    { "right", MouseButton::Right },
    { "middle", MouseButton::Middle },
    { "other", MouseButton::Other },
  } };

  constexpr std::array<NamedValue<GamepadButton>, 15> kGamepadButtons { {
    { "south", GamepadButton::South },
    { "east", GamepadButton::East },
    { "west", GamepadButton::West },
    { "north", GamepadButton::North },
    { "leftbumper", GamepadButton::LeftBumper },
    { "rightbumper", GamepadButton::RightBumper },
    { "back", GamepadButton::Back },
    { "start", GamepadButton::Start },
    { "guide", GamepadButton::Guide },
    { "leftthumb", GamepadButton::LeftThumb },
    { "rightthumb", GamepadButton::RightThumb },
    { "dpadup", GamepadButton::DpadUp },
    { "dpadright", GamepadButton::DpadRight },
    { "dpaddown", GamepadButton::DpadDown },
    { "dpadleft", GamepadButton::DpadLeft },
  } };

  constexpr std::array<NamedValue<GamepadAxis>, 6> kGamepadAxes { {
    { "leftx", GamepadAxis::LeftX },
    { "lefty", GamepadAxis::LeftY },
    { "rightx", GamepadAxis::RightX },
    { "righty", GamepadAxis::RightY },
    { "lefttrigger", GamepadAxis::LeftTrigger },
    { "righttrigger", GamepadAxis::RightTrigger },
  } };

  struct PendingKeyRelease {
    uint64_t release_frame = 0;
    Key key = Key::Unknown;
  };

  struct PendingMouseRelease {
    uint64_t release_frame = 0;
    MouseButton button = MouseButton::Left;
  };

  struct RemoteInputState {
    uint64_t current_frame = 0;
    bool started = false;
    bool in_frame = false;
    std::vector<PendingKeyRelease> key_releases;
    std::vector<PendingMouseRelease> mouse_releases;
  };

  std::string normalize_identifier(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
      if (ch == '_' || ch == '-' || ch == ' ') {
        continue;
      }
      result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
  }

  template<typename T, size_t N>
  std::optional<T>
  lookup_named_enum(const std::array<NamedValue<T>, N>& table, std::string_view text) {
    const auto normalized = normalize_identifier(text);
    for (const auto& entry : table) {
      if (entry.name == normalized) {
        return entry.value;
      }
    }
    return std::nullopt;
  }

  void decode_utf8(std::string_view text, std::vector<uint32_t>& out) {
    size_t index = 0;
    while (index < text.size()) {
      const auto lead = static_cast<unsigned char>(text[index]);
      if (lead < 0x80u) {
        out.push_back(lead);
        ++index;
        continue;
      }
      int length = 0;
      uint32_t codepoint = 0;
      if ((lead & 0xE0u) == 0xC0u) {
        length = 2;
        codepoint = lead & 0x1Fu;
      } else if ((lead & 0xF0u) == 0xE0u) {
        length = 3;
        codepoint = lead & 0x0Fu;
      } else if ((lead & 0xF8u) == 0xF0u) {
        length = 4;
        codepoint = lead & 0x07u;
      } else {
        out.push_back(0xFFFDu);
        ++index;
        continue;
      }
      if (index + static_cast<size_t>(length) > text.size()) {
        out.push_back(0xFFFDu);
        ++index;
        continue;
      }
      bool valid = true;
      for (int offset = 1; offset < length; ++offset) {
        const auto continuation = static_cast<unsigned char>(text[index + size_t(offset)]);
        if ((continuation & 0xC0u) != 0x80u) {
          valid = false;
          break;
        }
        codepoint = (codepoint << 6u) | (continuation & 0x3Fu);
      }
      if (
        !valid || (length == 2 && codepoint < 0x80u) || (length == 3 && codepoint < 0x800u)
        || (length == 4 && codepoint < 0x10000u) || codepoint > 0x10FFFFu
        || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)
      ) {
        out.push_back(0xFFFDu);
        ++index;
        continue;
      }
      out.push_back(codepoint);
      index += static_cast<size_t>(length);
    }
  }

  uint64_t next_auto_release_frame(const RemoteInputState& state) {
    if (state.in_frame) {
      return state.current_frame + 1;
    }
    const uint64_t next_frame = state.started ? state.current_frame + 1 : 0;
    return next_frame + 1;
  }

  void schedule_key_release(World& world, Key key) {
    auto& state = world.ensure_resource<RemoteInputState>();
    state.key_releases.push_back(PendingKeyRelease { next_auto_release_frame(state), key });
  }

  void schedule_mouse_release(World& world, MouseButton button) {
    auto& state = world.ensure_resource<RemoteInputState>();
    state.mouse_releases.push_back(PendingMouseRelease { next_auto_release_frame(state), button });
  }

  template<typename Pending, typename Event, typename Convert>
  void release_due_events(
    World& world,
    uint64_t current_frame,
    std::vector<Pending>& pending,
    Convert&& convert
  ) {
    if (pending.empty()) {
      return;
    }
    auto& events = world.ensure_resource<Events<Event>>();
    for (const auto& item : pending) {
      if (item.release_frame <= current_frame) {
        events.send(convert(item));
      }
    }
    std::erase_if(pending, [&](const Pending& item) {
      return item.release_frame <= current_frame;
    });
  }

  void advance_auto_release(World& world) {
    auto& state = world.ensure_resource<RemoteInputState>();
    if (state.started) {
      ++state.current_frame;
    } else {
      state.started = true;
    }
    state.in_frame = true;
    release_due_events<PendingKeyRelease, KeyEvent>(
      world,
      state.current_frame,
      state.key_releases,
      [](const PendingKeyRelease& pending) {
        return KeyEvent { pending.key, ButtonState::Released, false };
      }
    );
    release_due_events<PendingMouseRelease, MouseButtonEvent>(
      world,
      state.current_frame,
      state.mouse_releases,
      [](const PendingMouseRelease& pending) {
        return MouseButtonEvent { pending.button, ButtonState::Released };
      }
    );
  }

  StatusOr<IpcJson> input_key(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto key_name, ipc_json::required_string(params, "key"));
    HIERRO_ASSIGN_OR_RETURN(const auto state_name, ipc_json::required_string(params, "state"));
    const auto key = lookup_named_enum(kKeyNames, key_name);
    if (!key) {
      return InvalidArgument("unknown key: " + key_name);
    }
    HIERRO_ASSIGN_OR_RETURN(const auto repeat, ipc_json::optional_bool(params, "repeat"));
    const auto state = normalize_identifier(state_name);
    auto& events = world.ensure_resource<Events<KeyEvent>>();
    if (state == "pressed") {
      events.send(KeyEvent { *key, ButtonState::Pressed, repeat.value_or(false) });
    } else if (state == "released") {
      events.send(KeyEvent { *key, ButtonState::Released, repeat.value_or(false) });
    } else if (state == "tap") {
      events.send(KeyEvent { *key, ButtonState::Pressed, repeat.value_or(false) });
      schedule_key_release(world, *key);
    } else {
      return InvalidArgument("unknown key state: " + state_name);
    }
    IpcJson result;
    result["ok"] = true;
    result["key"] = key_name;
    result["state"] = state;
    return result;
  }

  StatusOr<IpcJson> input_mouse_button(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto button_name, ipc_json::required_string(params, "button"));
    HIERRO_ASSIGN_OR_RETURN(const auto state_name, ipc_json::required_string(params, "state"));
    const auto button = lookup_named_enum(kMouseButtons, button_name);
    if (!button) {
      return InvalidArgument("unknown mouse button: " + button_name);
    }
    const auto state = normalize_identifier(state_name);
    if (state != "pressed" && state != "released" && state != "click") {
      return InvalidArgument("unknown mouse button state: " + state_name);
    }
    HIERRO_ASSIGN_OR_RETURN(const auto x, ipc_json::optional_float(params, "x"));
    HIERRO_ASSIGN_OR_RETURN(const auto y, ipc_json::optional_float(params, "y"));
    if (x || y) {
      auto& input = world.ensure_resource<Input>();
      const auto current = input.mouse_position();
      const float target_x = x.value_or(current.x);
      const float target_y = y.value_or(current.y);
      auto& motions = world.ensure_resource<Events<MouseMotionEvent>>();
      motions.send(
        MouseMotionEvent {
          target_x - current.x,
          target_y - current.y,
          target_x,
          target_y,
        }
      );
    }
    auto& events = world.ensure_resource<Events<MouseButtonEvent>>();
    if (state == "pressed") {
      events.send(MouseButtonEvent { *button, ButtonState::Pressed });
    } else if (state == "released") {
      events.send(MouseButtonEvent { *button, ButtonState::Released });
    } else {
      events.send(MouseButtonEvent { *button, ButtonState::Pressed });
      schedule_mouse_release(world, *button);
    }
    IpcJson result;
    result["ok"] = true;
    result["button"] = button_name;
    result["state"] = state;
    if (x) {
      result["x"] = double(*x);
    }
    if (y) {
      result["y"] = double(*y);
    }
    return result;
  }

  StatusOr<IpcJson> input_mouse_move(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto x, ipc_json::optional_float(params, "x"));
    HIERRO_ASSIGN_OR_RETURN(const auto y, ipc_json::optional_float(params, "y"));
    HIERRO_ASSIGN_OR_RETURN(const auto raw_dx, ipc_json::optional_float(params, "dx"));
    HIERRO_ASSIGN_OR_RETURN(const auto raw_dy, ipc_json::optional_float(params, "dy"));
    if (!x && !y && !raw_dx && !raw_dy) {
      return InvalidArgument("input/mouse_move requires x/y or dx/dy");
    }
    auto& input = world.ensure_resource<Input>();
    const auto current = input.mouse_position();
    float target_x = current.x;
    float target_y = current.y;
    float dx = 0.f;
    float dy = 0.f;
    if (x || y) {
      target_x = x.value_or(current.x);
      target_y = y.value_or(current.y);
      dx = raw_dx.value_or(target_x - current.x);
      dy = raw_dy.value_or(target_y - current.y);
    } else {
      dx = raw_dx.value_or(0.f);
      dy = raw_dy.value_or(0.f);
      target_x = current.x + dx;
      target_y = current.y + dy;
    }
    auto& motions = world.ensure_resource<Events<MouseMotionEvent>>();
    motions.send(MouseMotionEvent { dx, dy, target_x, target_y });
    IpcJson result;
    result["ok"] = true;
    result["x"] = double(target_x);
    result["y"] = double(target_y);
    result["dx"] = double(dx);
    result["dy"] = double(dy);
    return result;
  }

  StatusOr<IpcJson> input_mouse_scroll(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto dx, ipc_json::optional_float(params, "dx"));
    HIERRO_ASSIGN_OR_RETURN(const auto dy, ipc_json::optional_float(params, "dy"));
    const float scroll_x = dx.value_or(0.f);
    const float scroll_y = dy.value_or(0.f);
    auto& scrolls = world.ensure_resource<Events<MouseScrollEvent>>();
    scrolls.send(MouseScrollEvent { scroll_x, scroll_y });
    IpcJson result;
    result["ok"] = true;
    result["dx"] = double(scroll_x);
    result["dy"] = double(scroll_y);
    return result;
  }

  StatusOr<IpcJson> input_text(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto text, ipc_json::required_string(params, "text"));
    std::vector<uint32_t> codepoints;
    decode_utf8(text, codepoints);
    auto& events = world.ensure_resource<Events<TextInputEvent>>();
    for (const uint32_t codepoint : codepoints) {
      events.send(TextInputEvent { codepoint });
    }
    IpcJson result;
    result["ok"] = true;
    result["count"] = IpcJson(static_cast<uint32_t>(codepoints.size()));
    return result;
  }

  GamepadState gamepad_patch_base(World& world, uint32_t index) {
    GamepadState state = world.ensure_resource<Input>().gamepad(index);
    if (auto* events = world.try_resource<Events<GamepadEvent>>(); events) {
      for (const auto& event : events->current()) {
        if (event.index == index) {
          state = event.state;
        }
      }
    }
    return state;
  }

  StatusOr<IpcJson> input_gamepad(World& world, const IpcJson& params) {
    uint32_t index = 0;
    if (const auto* index_value = ipc_json::member(params, "index"); index_value) {
      const auto parsed = ipc_json::uint32(*index_value);
      if (!parsed) {
        return InvalidArgument("input/gamepad 'index' must be a non-negative integer");
      }
      index = *parsed;
    }
    if (index >= kMaxGamepads) {
      return InvalidArgument("input/gamepad 'index' out of range");
    }
    HIERRO_ASSIGN_OR_RETURN(
      const auto connected_value,
      ipc_json::optional_bool(params, "connected")
    );
    HIERRO_ASSIGN_OR_RETURN(const auto name, ipc_json::optional_string(params, "name"));
    const bool connected = connected_value.value_or(true);

    std::vector<std::pair<GamepadButton, bool>> buttons;
    if (const auto* buttons_value = ipc_json::member(params, "buttons"); buttons_value) {
      const auto* object = buttons_value->get_if<IpcJson::object_t>();
      if (!object) {
        return InvalidArgument("input/gamepad 'buttons' must be an object");
      }
      buttons.reserve(object->size());
      for (const auto& [key, value] : *object) {
        const auto button = lookup_named_enum(kGamepadButtons, key);
        if (!button) {
          return InvalidArgument("unknown gamepad button: " + key);
        }
        if (!value.is_boolean()) {
          return InvalidArgument("gamepad button '" + key + "' must be a boolean");
        }
        buttons.emplace_back(*button, value.get<bool>());
      }
    }

    std::vector<std::pair<GamepadAxis, float>> axes;
    if (const auto* axes_value = ipc_json::member(params, "axes"); axes_value) {
      const auto* object = axes_value->get_if<IpcJson::object_t>();
      if (!object) {
        return InvalidArgument("input/gamepad 'axes' must be an object");
      }
      axes.reserve(object->size());
      for (const auto& [key, value] : *object) {
        const auto axis = lookup_named_enum(kGamepadAxes, key);
        if (!axis) {
          return InvalidArgument("unknown gamepad axis: " + key);
        }
        HIERRO_ASSIGN_OR_RETURN(const auto parsed_value, ipc_json::finite_float(value, key));
        axes.emplace_back(*axis, parsed_value);
      }
    }

    GamepadState next = gamepad_patch_base(world, index);
    if (!connected) {
      next = GamepadState {};
      next.connected = false;
    } else {
      next.connected = true;
    }
    if (name) {
      next.name = *name;
    }
    for (const auto& [button, pressed] : buttons) {
      next.buttons[static_cast<size_t>(button)] = pressed;
    }
    for (const auto& [axis, value] : axes) {
      next.axes[static_cast<size_t>(axis)] = value;
    }
    world.ensure_resource<Events<GamepadEvent>>().send(GamepadEvent { index, std::move(next) });

    IpcJson result;
    result["ok"] = true;
    result["index"] = IpcJson(index);
    result["connected"] = connected;
    return result;
  }

  StatusOr<IpcJson> input_file_drop(World& world, const IpcJson& params) {
    HIERRO_ASSIGN_OR_RETURN(const auto paths, ipc_json::string_list(params, "paths"));
    FileDropEvent event;
    event.paths.reserve(paths.size());
    for (const auto& path : paths) {
      event.paths.emplace_back(path);
    }
    auto& events = world.ensure_resource<Events<FileDropEvent>>();
    events.send(std::move(event));
    IpcJson result;
    result["ok"] = true;
    result["count"] = IpcJson(static_cast<uint32_t>(paths.size()));
    return result;
  }

  StatusOr<IpcJson> input_clipboard(World& world, const IpcJson& params) {
    auto& clipboard = world.ensure_resource<Clipboard>();
    if (const auto* text_value = ipc_json::member(params, "text"); text_value) {
      if (!text_value->is_null()) {
        if (!text_value->is_string()) {
          return InvalidArgument("input/clipboard 'text' must be a string");
        }
        clipboard.write(text_value->get<std::string>());
      }
    }
    IpcJson result;
    result["text"] = clipboard.read();
    return result;
  }

} // namespace

void register_input_remote_methods(RemoteServer& server, App& app) {
  app.add_system(Stage::First, [](World& world) -> hierro::Status {
    advance_auto_release(world);
    return hierro::Ok();
  });
  app.add_system(Stage::Last, [](World& world) -> hierro::Status {
    if (auto* state = world.try_resource<RemoteInputState>()) {
      state->in_frame = false;
    }
    return hierro::Ok();
  });
  server.register_method("input/key", [](World& world, const IpcJson& params) {
    return input_key(world, params);
  });
  server.register_method("input/mouse_button", [](World& world, const IpcJson& params) {
    return input_mouse_button(world, params);
  });
  server.register_method("input/mouse_move", [](World& world, const IpcJson& params) {
    return input_mouse_move(world, params);
  });
  server.register_method("input/mouse_scroll", [](World& world, const IpcJson& params) {
    return input_mouse_scroll(world, params);
  });
  server.register_method("input/text", [](World& world, const IpcJson& params) {
    return input_text(world, params);
  });
  server.register_method("input/gamepad", [](World& world, const IpcJson& params) {
    return input_gamepad(world, params);
  });
  server.register_method("input/file_drop", [](World& world, const IpcJson& params) {
    return input_file_drop(world, params);
  });
  server.register_method("input/clipboard", [](World& world, const IpcJson& params) {
    return input_clipboard(world, params);
  });
}

} // namespace hierro
