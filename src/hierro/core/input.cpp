#include "hierro/core/input.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/world.hpp"
#include <algorithm>
#include <cmath>

namespace hierro {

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
    next.just_pressed[button] = pressed && (!was_pressed || was_just_pressed);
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
