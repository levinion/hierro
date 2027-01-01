#include "hierro/core/input/input.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/ecs/world.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace hierro {
namespace {

  std::string normalize_input_name(std::string_view text) {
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

  template<typename T>
  struct NamedInput {
    std::string_view name;
    T value;
  };

  constexpr std::array<NamedInput<Key>, 74> kKeyNames { {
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
    { "pageup", Key::PageUp },
    { "pagedown", Key::PageDown },
    { "insert", Key::Insert },
    { "capslock", Key::CapsLock },
    { "numlock", Key::NumLock },
  } };

  constexpr std::array<NamedInput<MouseButton>, 6> kMouseButtons { {
    { "left", MouseButton::Left },
    { "right", MouseButton::Right },
    { "middle", MouseButton::Middle },
    { "other", MouseButton::Other },
    { "side", MouseButton::Side },
    { "extra", MouseButton::Extra },
  } };

  constexpr std::array<NamedInput<ScrollDirection>, 4> kScrollDirections { {
    { "wheelup", ScrollDirection::WheelUp },
    { "wheeldown", ScrollDirection::WheelDown },
    { "wheelleft", ScrollDirection::WheelLeft },
    { "wheelright", ScrollDirection::WheelRight },
  } };

  constexpr std::array<NamedInput<GamepadButton>, 15> kGamepadButtons { {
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

  constexpr std::array<NamedInput<GamepadAxis>, 6> kGamepadAxes { {
    { "leftx", GamepadAxis::LeftX },
    { "lefty", GamepadAxis::LeftY },
    { "rightx", GamepadAxis::RightX },
    { "righty", GamepadAxis::RightY },
    { "lefttrigger", GamepadAxis::LeftTrigger },
    { "righttrigger", GamepadAxis::RightTrigger },
  } };

  template<typename T, size_t N>
  std::optional<T>
  parse_named_input(const std::array<NamedInput<T>, N>& table, std::string_view name) {
    const auto normalized = normalize_input_name(name);
    for (const auto& entry : table) {
      if (entry.name == normalized) {
        return entry.value;
      }
    }
    return std::nullopt;
  }

  template<typename T, size_t N>
  std::string_view named_input_name(const std::array<NamedInput<T>, N>& table, T value) {
    for (const auto& entry : table) {
      if (entry.value == value) {
        return entry.name;
      }
    }
    return "unknown";
  }

  std::string_view trim_ascii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
      text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
      text.remove_suffix(1);
    }
    return text;
  }

  std::string lowercase_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
      result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
  }

  std::string canonical_key_lookup(std::string_view name) {
    auto normalized = normalize_input_name(name);
    if (normalized == "return") {
      return "enter";
    }
    if (normalized == "esc") {
      return "escape";
    }
    if (normalized == "bs") {
      return "backspace";
    }
    if (normalized == "del") {
      return "delete";
    }
    if (normalized == "pgup" || normalized == "prior") {
      return "pageup";
    }
    if (normalized == "pgdn" || normalized == "next") {
      return "pagedown";
    }
    if (normalized == "ins") {
      return "insert";
    }
    return normalized;
  }

  std::optional<KeyModifiers> parse_modifier_token(std::string_view token) {
    if (token == "shift") {
      return KeyModifiers::Shift;
    }
    if (token == "ctrl" || token == "control") {
      return KeyModifiers::Ctrl;
    }
    if (token == "alt" || token == "mod1") {
      return KeyModifiers::Alt;
    }
    if (token == "super" || token == "mod4" || token == "logo") {
      return KeyModifiers::Super;
    }
    return std::nullopt;
  }

  std::string canonical_chord_key(std::string_view raw) {
    const auto trimmed = trim_ascii(raw);
    const auto lower = lowercase_ascii(trimmed);
    const auto compact = normalize_input_name(trimmed);
    if (compact == "return" || compact == "enter") {
      return "enter";
    }
    if (compact == "esc" || compact == "escape") {
      return "escape";
    }
    if (compact == "bs" || compact == "backspace") {
      return "backspace";
    }
    if (compact == "del" || compact == "delete") {
      return "delete";
    }
    if (compact == "pgup" || compact == "pageup") {
      return "page_up";
    }
    if (compact == "pgdn" || compact == "pagedown") {
      return "page_down";
    }
    return lower;
  }

  std::string key_chord_display(Key key) {
    if (key >= Key::A && key <= Key::Z) {
      return std::string(1, static_cast<char>('A' + (static_cast<int>(key) - static_cast<int>(Key::A))));
    }
    switch (key) {
      case Key::PageUp:
        return "PageUp";
      case Key::PageDown:
        return "PageDown";
      case Key::CapsLock:
        return "CapsLock";
      case Key::NumLock:
        return "NumLock";
      case Key::LeftShift:
        return "LeftShift";
      case Key::RightShift:
        return "RightShift";
      case Key::LeftControl:
        return "LeftControl";
      case Key::RightControl:
        return "RightControl";
      case Key::LeftAlt:
        return "LeftAlt";
      case Key::RightAlt:
        return "RightAlt";
      case Key::LeftSuper:
        return "LeftSuper";
      case Key::RightSuper:
        return "RightSuper";
      default:
        break;
    }
    const auto name = named_input_name(kKeyNames, key);
    std::string result(name.empty() ? std::string("unknown") : std::string(name));
    if (!result.empty() && result.front() >= 'a' && result.front() <= 'z') {
      result.front() = static_cast<char>(result.front() - 'a' + 'A');
    }
    return result;
  }

} // namespace

std::string Clipboard::read() const {
  return this->get_text ? this->get_text() : this->fallback_text;
}

void Clipboard::write(std::string_view text) {
  this->fallback_text = std::string(text);
  if (this->set_text) {
    this->set_text(text);
  }
}

bool GamepadState::pressed(GamepadButton button) const {
  const auto index = static_cast<size_t>(button);
  return index < this->buttons.size() && this->buttons[index];
}

bool GamepadState::was_just_pressed(GamepadButton button) const {
  const auto index = static_cast<size_t>(button);
  return index < this->just_pressed.size() && this->just_pressed[index];
}

bool GamepadState::was_just_released(GamepadButton button) const {
  const auto index = static_cast<size_t>(button);
  return index < this->just_released.size() && this->just_released[index];
}

float GamepadState::axis(GamepadAxis axis, float deadzone) const {
  const auto index = static_cast<size_t>(axis);
  if (index >= this->axes.size()) {
    return 0.f;
  }
  const float value = this->axes[index];
  const float threshold = std::clamp(deadzone, 0.f, 0.99f);
  if (std::abs(value) <= threshold) {
    return 0.f;
  }
  return std::copysign((std::abs(value) - threshold) / (1.f - threshold), value);
}

std::string encode_utf8(uint32_t codepoint) {
  if (codepoint > 0x10FFFFu || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
    codepoint = 0xFFFDu;
  }
  std::string result;
  if (codepoint <= 0x7Fu) {
    result.push_back(static_cast<char>(codepoint));
  } else if (codepoint <= 0x7FFu) {
    result.push_back(static_cast<char>(0xC0u | (codepoint >> 6u)));
    result.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  } else if (codepoint <= 0xFFFFu) {
    result.push_back(static_cast<char>(0xE0u | (codepoint >> 12u)));
    result.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
    result.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  } else {
    result.push_back(static_cast<char>(0xF0u | (codepoint >> 18u)));
    result.push_back(static_cast<char>(0x80u | ((codepoint >> 12u) & 0x3Fu)));
    result.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
    result.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
  }
  return result;
}

std::optional<Key> parse_key(std::string_view name) {
  return parse_named_input(kKeyNames, canonical_key_lookup(name));
}

std::string_view key_name(Key key) {
  return named_input_name(kKeyNames, key);
}

std::optional<MouseButton> parse_mouse_button(std::string_view name) {
  auto normalized = normalize_input_name(name);
  if (normalized.starts_with("mouse")) {
    normalized.erase(0, 5);
    if (normalized.starts_with(":")) {
      normalized.erase(0, 1);
    }
  }
  return parse_named_input(kMouseButtons, normalized);
}

std::string_view mouse_button_name(MouseButton button) {
  return named_input_name(kMouseButtons, button);
}

std::optional<GamepadButton> parse_gamepad_button(std::string_view name) {
  return parse_named_input(kGamepadButtons, name);
}

std::string_view gamepad_button_name(GamepadButton button) {
  return named_input_name(kGamepadButtons, button);
}

std::optional<GamepadAxis> parse_gamepad_axis(std::string_view name) {
  return parse_named_input(kGamepadAxes, name);
}

std::string_view gamepad_axis_name(GamepadAxis axis) {
  return named_input_name(kGamepadAxes, axis);
}

std::optional<ScrollDirection> parse_scroll_direction(std::string_view name) {
  const auto normalized = normalize_input_name(name);
  for (const auto& entry : kScrollDirections) {
    if (entry.name == normalized) {
      return entry.value;
    }
  }
  if (normalized == "up" || normalized == "scrollup") {
    return ScrollDirection::WheelUp;
  }
  if (normalized == "down" || normalized == "scrolldown") {
    return ScrollDirection::WheelDown;
  }
  if (normalized == "left" || normalized == "scrollleft") {
    return ScrollDirection::WheelLeft;
  }
  if (normalized == "right" || normalized == "scrollright") {
    return ScrollDirection::WheelRight;
  }
  return std::nullopt;
}

std::string_view scroll_direction_name(ScrollDirection direction) {
  return named_input_name(kScrollDirections, direction);
}

std::optional<ChordTokens> parse_chord_tokens(std::string_view pattern) {
  ChordTokens result;
  bool has_key = false;
  bool has_token = false;
  size_t start = 0;
  while (start <= pattern.size()) {
    const auto plus = pattern.find('+', start);
    const auto raw = pattern.substr(
      start,
      plus == std::string_view::npos ? std::string_view::npos : plus - start
    );
    const auto token = trim_ascii(raw);
    if (token.empty()) {
      return std::nullopt;
    }
    has_token = true;
    const auto lower = lowercase_ascii(token);
    if (const auto modifier = parse_modifier_token(lower); modifier) {
      result.modifiers |= *modifier;
    } else {
      if (has_key) {
        return std::nullopt;
      }
      result.key = canonical_chord_key(token);
      if (result.key.empty()) {
        return std::nullopt;
      }
      has_key = true;
    }
    if (plus == std::string_view::npos) {
      break;
    }
    start = plus + 1;
  }
  if (!has_token || !has_key) {
    return std::nullopt;
  }
  return result;
}

std::optional<InputChord> parse_chord(std::string_view pattern) {
  auto tokens = parse_chord_tokens(pattern);
  if (!tokens) {
    return std::nullopt;
  }
  InputChord chord;
  chord.modifiers = tokens->modifiers;
  auto key = tokens->key;
  if (key.starts_with("key:")) {
    key.erase(0, 4);
  }
  if (key.starts_with("mouse")) {
    auto button = parse_mouse_button(key);
    if (!button) {
      return std::nullopt;
    }
    chord.trigger = *button;
    return chord;
  }
  if (key.starts_with("scroll:")) {
    const auto direction = parse_scroll_direction(key.substr(7));
    if (!direction) {
      return std::nullopt;
    }
    chord.trigger = *direction;
    return chord;
  }
  if (key.starts_with("scroll") || key.starts_with("wheel")) {
    const auto direction = parse_scroll_direction(key);
    if (!direction) {
      return std::nullopt;
    }
    chord.trigger = *direction;
    return chord;
  }
  const auto parsed_key = parse_key(key);
  if (!parsed_key || *parsed_key == Key::Unknown) {
    return std::nullopt;
  }
  chord.trigger = *parsed_key;
  return chord;
}

std::string chord_name(const InputChord& chord) {
  std::string result;
  const auto append_modifier = [&](KeyModifiers modifier, std::string_view label) {
    if (!has_modifier(chord.modifiers, modifier)) {
      return;
    }
    if (!result.empty()) {
      result.push_back('+');
    }
    result.append(label);
  };
  append_modifier(KeyModifiers::Ctrl, "Ctrl");
  append_modifier(KeyModifiers::Alt, "Alt");
  append_modifier(KeyModifiers::Shift, "Shift");
  append_modifier(KeyModifiers::Super, "Super");
  if (!result.empty()) {
    result.push_back('+');
  }
  if (const auto* key = std::get_if<Key>(&chord.trigger); key) {
    result += key_chord_display(*key);
  } else if (const auto* button = std::get_if<MouseButton>(&chord.trigger); button) {
    result += "mouse:";
    result += mouse_button_name(*button);
  } else if (const auto* direction = std::get_if<ScrollDirection>(&chord.trigger); direction) {
    result += "scroll:";
    result += scroll_direction_name(*direction);
  }
  return result;
}

bool Input::pressed(Key key) const {
  return this->pressed_keys_.contains(key);
}

bool Input::just_pressed(Key key) const {
  return this->just_pressed_keys_.contains(key);
}

bool Input::just_released(Key key) const {
  return this->just_released_keys_.contains(key);
}

bool Input::pressed(MouseButton button) const {
  return this->pressed_buttons_.contains(button);
}

bool Input::just_pressed(MouseButton button) const {
  return this->just_pressed_buttons_.contains(button);
}

bool Input::just_released(MouseButton button) const {
  return this->just_released_buttons_.contains(button);
}

KeyModifiers Input::modifiers() const {
  KeyModifiers result = KeyModifiers::None;
  if (this->pressed(Key::LeftShift) || this->pressed(Key::RightShift)) {
    result |= KeyModifiers::Shift;
  }
  if (this->pressed(Key::LeftControl) || this->pressed(Key::RightControl)) {
    result |= KeyModifiers::Ctrl;
  }
  if (this->pressed(Key::LeftAlt) || this->pressed(Key::RightAlt)) {
    result |= KeyModifiers::Alt;
  }
  if (this->pressed(Key::LeftSuper) || this->pressed(Key::RightSuper)) {
    result |= KeyModifiers::Super;
  }
  return result;
}

glm::vec2 Input::mouse_position() const {
  return this->mouse_position_;
}

glm::vec2 Input::mouse_delta() const {
  return this->mouse_delta_;
}

glm::vec2 Input::scroll_delta() const {
  return this->scroll_delta_;
}

std::span<const uint32_t> Input::text_inputs() const {
  return this->text_inputs_;
}

const GamepadState& Input::gamepad(uint32_t index) const {
  static const GamepadState empty;
  return index < kMaxGamepads ? this->gamepads_[index] : empty;
}

GamepadState& Input::gamepad(uint32_t index) {
  static GamepadState empty;
  return index < kMaxGamepads ? this->gamepads_[index] : empty;
}

void Input::begin_frame() {
  this->just_pressed_keys_.clear();
  this->just_released_keys_.clear();
  this->just_pressed_buttons_.clear();
  this->just_released_buttons_.clear();
  this->mouse_delta_ = glm::vec2(0.f);
  this->scroll_delta_ = glm::vec2(0.f);
  this->text_inputs_.clear();
  for (auto& gamepad : this->gamepads_) {
    gamepad.just_pressed.fill(false);
    gamepad.just_released.fill(false);
  }
}

void Input::apply(const KeyEvent& event) {
  if (event.state == ButtonState::Pressed) {
    const bool was_pressed = this->pressed_keys_.contains(event.key);
    this->pressed_keys_.insert(event.key);
    if (!was_pressed || !event.repeat) {
      this->just_pressed_keys_.insert(event.key);
    }
  } else {
    this->pressed_keys_.erase(event.key);
    this->just_released_keys_.insert(event.key);
  }
}

void Input::apply(const MouseButtonEvent& event) {
  if (event.state == ButtonState::Pressed) {
    this->pressed_buttons_.insert(event.button);
    this->just_pressed_buttons_.insert(event.button);
  } else {
    this->pressed_buttons_.erase(event.button);
    this->just_released_buttons_.insert(event.button);
  }
}

void Input::apply(const MouseMotionEvent& event) {
  this->mouse_position_ = glm::vec2(event.x, event.y);
  this->mouse_delta_ += glm::vec2(event.dx, event.dy);
}

void Input::apply(const MouseScrollEvent& event) {
  this->scroll_delta_ += glm::vec2(event.dx, event.dy);
}

void Input::apply(const TextInputEvent& event) {
  this->text_inputs_.push_back(event.codepoint);
}

void Input::apply(const GamepadEvent& event) {
  if (event.index >= kMaxGamepads) {
    return;
  }
  GamepadState next = event.state;
  auto& current = this->gamepads_[event.index];
  for (size_t button = 0; button < next.buttons.size(); ++button) {
    const bool pressed = next.buttons[button];
    const bool was_pressed = current.buttons[button];
    const bool was_just_pressed = current.just_pressed[button] && was_pressed;
    const bool was_just_released = current.just_released[button] && !was_pressed;
    next.just_pressed[button] = pressed && (!was_pressed || was_just_pressed);
    next.just_released[button] = !pressed && (was_pressed || was_just_released);
  }
  current = std::move(next);
}

std::string_view InputPlugin::name() const {
  return "input";
}

namespace {
  template<typename Event>
  void drain_input_events(World& world, Input& input) {
    auto& events = world.resource<Events<Event>>();
    for (const auto& event : events.current()) {
      input.apply(event);
    }
    events.update();
  }
} // namespace

hierro::Status InputPlugin::build(App& app) {
  auto& world = app.world();
  world.ensure_resource<Input>();
  world.ensure_resource<CursorOptions>();
  world.ensure_resource<Events<KeyEvent>>();
  world.ensure_resource<Events<MouseButtonEvent>>();
  world.ensure_resource<Events<MouseMotionEvent>>();
  world.ensure_resource<Events<MouseScrollEvent>>();
  world.ensure_resource<Events<TextInputEvent>>();
  world.ensure_resource<Events<GamepadEvent>>();
  world.ensure_resource<Events<FileDropEvent>>();
  world.ensure_resource<Clipboard>();

  app.add_system(Stage::PreUpdate, [](World& world) -> hierro::Status {
    auto& input = world.resource<Input>();
    input.begin_frame();
    drain_input_events<KeyEvent>(world, input);
    drain_input_events<MouseButtonEvent>(world, input);
    drain_input_events<MouseMotionEvent>(world, input);
    drain_input_events<MouseScrollEvent>(world, input);
    drain_input_events<TextInputEvent>(world, input);
    drain_input_events<GamepadEvent>(world, input);
    world.resource<Events<FileDropEvent>>().update();
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
