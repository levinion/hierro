#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/status.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace hierro {

enum class Key : uint16_t {
  Unknown = 0,
  A,
  B,
  C,
  D,
  E,
  F,
  G,
  H,
  I,
  J,
  K,
  L,
  M,
  N,
  O,
  P,
  Q,
  R,
  S,
  T,
  U,
  V,
  W,
  X,
  Y,
  Z,
  Num0,
  Num1,
  Num2,
  Num3,
  Num4,
  Num5,
  Num6,
  Num7,
  Num8,
  Num9,
  Space,
  Escape,
  Enter,
  Tab,
  Backspace,
  Delete,
  Home,
  End,
  LeftShift,
  RightShift,
  LeftControl,
  RightControl,
  LeftAlt,
  RightAlt,
  Up,
  Down,
  Left,
  Right,
  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12,
};

enum class MouseButton : uint8_t { Left = 0, Right, Middle, Other };

enum class ButtonState : uint8_t { Released = 0, Pressed };

struct KeyEvent {
  Key key = Key::Unknown;
  ButtonState state = ButtonState::Released;
  bool repeat = false;
};

struct MouseButtonEvent {
  MouseButton button = MouseButton::Left;
  ButtonState state = ButtonState::Released;
};

struct MouseMotionEvent {
  float dx = 0.f;
  float dy = 0.f;
  float x = 0.f;
  float y = 0.f;
};

struct MouseScrollEvent {
  float dx = 0.f;
  float dy = 0.f;
};

struct TextInputEvent {
  uint32_t codepoint = 0;
};

// Encodes a valid Unicode scalar value as UTF-8. Invalid scalar values are
// replaced with U+FFFD so callers never receive malformed text.
std::string encode_utf8(uint32_t codepoint);

struct InputBatch {
  std::vector<KeyEvent> keys;
  std::vector<MouseButtonEvent> mouse_buttons;
  std::vector<MouseMotionEvent> mouse_motions;
  std::vector<MouseScrollEvent> mouse_scrolls;
  std::vector<TextInputEvent> text_inputs;
};

// Written by any UI frontend, read by gameplay/input plugins.
struct UiInputCapture {
  bool want_mouse = false;
  bool want_keyboard = false;
};

struct CursorOptions {
  bool locked = false;
};

class Input {
public:
  bool pressed(Key key) const;
  bool just_pressed(Key key) const;
  bool just_released(Key key) const;

  bool pressed(MouseButton button) const;
  bool just_pressed(MouseButton button) const;
  bool just_released(MouseButton button) const;

  glm::vec2 mouse_position() const;
  glm::vec2 mouse_delta() const;
  glm::vec2 scroll_delta() const;
  std::span<const uint32_t> text_inputs() const;

  void begin_frame();
  void apply(const KeyEvent& event);
  void apply(const MouseButtonEvent& event);
  void apply(const MouseMotionEvent& event);
  void apply(const MouseScrollEvent& event);
  void apply(const TextInputEvent& event);

private:
  std::unordered_set<Key> pressed_keys_;
  std::unordered_set<Key> just_pressed_keys_;
  std::unordered_set<Key> just_released_keys_;
  std::unordered_set<MouseButton> pressed_buttons_;
  std::unordered_set<MouseButton> just_pressed_buttons_;
  std::unordered_set<MouseButton> just_released_buttons_;
  glm::vec2 mouse_position_ { 0.f };
  glm::vec2 mouse_delta_ { 0.f };
  glm::vec2 scroll_delta_ { 0.f };
  std::vector<uint32_t> text_inputs_;
};

class InputPlugin final: public Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
