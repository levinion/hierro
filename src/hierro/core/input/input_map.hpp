#pragma once

#include "hierro/core/input/input.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace hierro {

class World;

struct InputBinding {
  std::variant<Key, MouseButton, GamepadButton, ScrollDirection> value { Key::Unknown };
  KeyModifiers modifiers = KeyModifiers::None;

  static InputBinding key(Key key) {
    return InputBinding { key };
  }

  static InputBinding mouse(MouseButton button) {
    return InputBinding { button };
  }

  static InputBinding gamepad(GamepadButton button) {
    return InputBinding { button };
  }

  static InputBinding chord(Key key, KeyModifiers mods = KeyModifiers::None) {
    InputBinding binding;
    binding.value = key;
    binding.modifiers = mods;
    return binding;
  }

  static InputBinding from_chord(const InputChord& chord) {
    InputBinding binding;
    binding.modifiers = chord.modifiers;
    std::visit(
      [&binding](auto trigger) { binding.value = trigger; },
      chord.trigger
    );
    return binding;
  }
};

struct AxisBinding {
  enum class Kind : uint8_t { GamepadAxis, DigitalPair };

  Kind kind = Kind::DigitalPair;
  GamepadAxis axis = GamepadAxis::LeftX;
  InputBinding negative {};
  InputBinding positive {};
  float scale = 1.f;
  float deadzone = 0.12f;

  static AxisBinding gamepad_axis(GamepadAxis axis, float scale = 1.f, float deadzone = 0.12f) {
    AxisBinding binding;
    binding.kind = Kind::GamepadAxis;
    binding.axis = axis;
    binding.scale = scale;
    binding.deadzone = deadzone;
    return binding;
  }

  static AxisBinding digital_pair(InputBinding negative, InputBinding positive, float scale = 1.f) {
    AxisBinding binding;
    binding.kind = Kind::DigitalPair;
    binding.negative = std::move(negative);
    binding.positive = std::move(positive);
    binding.scale = scale;
    return binding;
  }
};

class InputMap {
public:
  InputMap& bind(std::string action, InputBinding binding);
  InputMap& unbind(std::string_view action);
  InputMap& bind_axis(std::string name, AxisBinding binding);
  InputMap& unbind_axis(std::string_view name);
  void clear();

  bool pressed(const Input& input, std::string_view action, uint32_t gamepad_index = 0) const;
  bool just_pressed(const Input& input, std::string_view action, uint32_t gamepad_index = 0) const;
  bool just_released(const Input& input, std::string_view action, uint32_t gamepad_index = 0) const;
  float axis(const Input& input, std::string_view name, uint32_t gamepad_index = 0) const;

private:
  friend StatusOr<JsonValue> serialize_input_map(const InputMap& map);

  std::map<std::string, std::vector<InputBinding>, std::less<>> actions_;
  std::map<std::string, std::vector<AxisBinding>, std::less<>> axes_;
};

StatusOr<JsonValue> serialize_input_map(const InputMap& map);
Status apply_input_map_json(InputMap& map, const JsonValue& document);
Status load_layered_input_map(World& world, const std::filesystem::path& logical_path);

} // namespace hierro
