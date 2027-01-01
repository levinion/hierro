#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <variant>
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
  LeftSuper,
  RightSuper,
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
  PageUp,
  PageDown,
  Insert,
  CapsLock,
  NumLock,
};

enum class MouseButton : uint8_t { Left = 0, Right, Middle, Other, Side, Extra };

enum class ScrollDirection : uint8_t { WheelUp = 0, WheelDown, WheelLeft, WheelRight };

enum class KeyModifiers : uint8_t {
  None = 0,
  Shift = 1u << 0,
  Ctrl = 1u << 1,
  Alt = 1u << 2,
  Super = 1u << 3,
};

constexpr KeyModifiers operator|(KeyModifiers lhs, KeyModifiers rhs) {
  return static_cast<KeyModifiers>(
    static_cast<uint8_t>(lhs) | static_cast<uint8_t>(rhs)
  );
}

constexpr KeyModifiers operator&(KeyModifiers lhs, KeyModifiers rhs) {
  return static_cast<KeyModifiers>(
    static_cast<uint8_t>(lhs) & static_cast<uint8_t>(rhs)
  );
}

constexpr KeyModifiers& operator|=(KeyModifiers& lhs, KeyModifiers rhs) {
  lhs = lhs | rhs;
  return lhs;
}

constexpr KeyModifiers& operator&=(KeyModifiers& lhs, KeyModifiers rhs) {
  lhs = lhs & rhs;
  return lhs;
}

constexpr bool has_modifier(KeyModifiers value, KeyModifiers required) {
  return (static_cast<uint8_t>(value) & static_cast<uint8_t>(required))
    == static_cast<uint8_t>(required);
}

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

struct PointerHit {
  glm::vec2 screen_position { 0.f };
  std::optional<glm::vec3> world_position;
  std::optional<glm::vec3> world_normal;
  float distance = 0.f;
};

struct PointerEnter {
  PointerHit hit {};
};

struct PointerLeave {
  PointerHit hit {};
};

struct PointerDown {
  MouseButton button = MouseButton::Left;
  PointerHit hit {};
};

struct PointerUp {
  MouseButton button = MouseButton::Left;
  PointerHit hit {};
};

struct PointerClick {
  MouseButton button = MouseButton::Left;
  PointerHit hit {};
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

struct FileDropEvent {
  std::vector<std::filesystem::path> paths;
};

struct Clipboard {
  std::function<std::string()> get_text;
  std::function<void(std::string_view)> set_text;
  std::string fallback_text;

  std::string read() const;
  void write(std::string_view text);
};

inline constexpr uint32_t kMaxGamepads = 4;

enum class GamepadButton : uint8_t {
  South = 0,
  East,
  West,
  North,
  LeftBumper,
  RightBumper,
  Back,
  Start,
  Guide,
  LeftThumb,
  RightThumb,
  DpadUp,
  DpadRight,
  DpadDown,
  DpadLeft,
  Count,
};

enum class GamepadAxis : uint8_t {
  LeftX = 0,
  LeftY,
  RightX,
  RightY,
  LeftTrigger,
  RightTrigger,
  Count,
};

struct GamepadState {
  bool connected = false;
  std::string name;
  std::array<bool, static_cast<size_t>(GamepadButton::Count)> buttons {};
  std::array<bool, static_cast<size_t>(GamepadButton::Count)> just_pressed {};
  std::array<bool, static_cast<size_t>(GamepadButton::Count)> just_released {};
  std::array<float, static_cast<size_t>(GamepadAxis::Count)> axes {};

  bool pressed(GamepadButton button) const;
  bool was_just_pressed(GamepadButton button) const;
  bool was_just_released(GamepadButton button) const;
  float axis(GamepadAxis axis, float deadzone = 0.12f) const;
};

struct GamepadEvent {
  uint32_t index = 0;
  GamepadState state {};
};

// Encodes a valid Unicode scalar value as UTF-8. Invalid scalar values are
// replaced with U+FFFD so callers never receive malformed text.
std::string encode_utf8(uint32_t codepoint);

std::optional<Key> parse_key(std::string_view name);
std::string_view key_name(Key key);
std::optional<MouseButton> parse_mouse_button(std::string_view name);
std::string_view mouse_button_name(MouseButton button);
std::optional<GamepadButton> parse_gamepad_button(std::string_view name);
std::string_view gamepad_button_name(GamepadButton button);
std::optional<GamepadAxis> parse_gamepad_axis(std::string_view name);
std::string_view gamepad_axis_name(GamepadAxis axis);
std::optional<ScrollDirection> parse_scroll_direction(std::string_view name);
std::string_view scroll_direction_name(ScrollDirection direction);

struct ChordTokens {
  KeyModifiers modifiers = KeyModifiers::None;
  std::string key;
};

struct InputChord {
  KeyModifiers modifiers = KeyModifiers::None;
  std::variant<Key, MouseButton, ScrollDirection> trigger { Key::Unknown };
};

std::optional<ChordTokens> parse_chord_tokens(std::string_view pattern);
std::optional<InputChord> parse_chord(std::string_view pattern);
std::string chord_name(const InputChord& chord);

struct InputBatch {
  std::vector<KeyEvent> keys;
  std::vector<MouseButtonEvent> mouse_buttons;
  std::vector<MouseMotionEvent> mouse_motions;
  std::vector<MouseScrollEvent> mouse_scrolls;
  std::vector<TextInputEvent> text_inputs;
  std::vector<FileDropEvent> file_drops;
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

  KeyModifiers modifiers() const;
  glm::vec2 mouse_position() const;
  glm::vec2 mouse_delta() const;
  glm::vec2 scroll_delta() const;
  std::span<const uint32_t> text_inputs() const;
  const GamepadState& gamepad(uint32_t index = 0) const;
  GamepadState& gamepad(uint32_t index = 0);

  void begin_frame();
  void apply(const KeyEvent& event);
  void apply(const MouseButtonEvent& event);
  void apply(const MouseMotionEvent& event);
  void apply(const MouseScrollEvent& event);
  void apply(const TextInputEvent& event);
  void apply(const GamepadEvent& event);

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
  std::array<GamepadState, kMaxGamepads> gamepads_;
};

class InputPlugin final: public Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
