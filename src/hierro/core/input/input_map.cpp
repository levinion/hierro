#include "hierro/core/input/input_map.hpp"

#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/ecs/world.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace hierro {
namespace {

  const JsonValue* json_member(const JsonValue& value, std::string_view key) {
    const auto* object = value.get_if<JsonValue::object_t>();
    if (!object) {
      return nullptr;
    }
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &found->second;
  }

  std::string lowercase_ascii(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (const char ch : text) {
      result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
  }

  bool binding_modifiers_match(const Input& input, const InputBinding& binding) {
    return binding.modifiers == KeyModifiers::None
      || input.modifiers() == binding.modifiers;
  }

  bool scroll_matches(const Input& input, ScrollDirection direction) {
    const auto delta = input.scroll_delta();
    switch (direction) {
      case ScrollDirection::WheelUp:
        return delta.y > 0.f;
      case ScrollDirection::WheelDown:
        return delta.y < 0.f;
      case ScrollDirection::WheelLeft:
        return delta.x < 0.f;
      case ScrollDirection::WheelRight:
        return delta.x > 0.f;
    }
    return false;
  }

  bool binding_pressed(const Input& input, const InputBinding& binding, uint32_t gamepad_index) {
    if (!binding_modifiers_match(input, binding)) {
      return false;
    }
    if (const auto* key = std::get_if<Key>(&binding.value); key) {
      return input.pressed(*key);
    }
    if (const auto* button = std::get_if<MouseButton>(&binding.value); button) {
      return input.pressed(*button);
    }
    if (const auto* gamepad_button = std::get_if<GamepadButton>(&binding.value); gamepad_button) {
      return input.gamepad(gamepad_index).pressed(*gamepad_button);
    }
    if (const auto* direction = std::get_if<ScrollDirection>(&binding.value); direction) {
      return scroll_matches(input, *direction);
    }
    return false;
  }

  bool
  binding_just_pressed(const Input& input, const InputBinding& binding, uint32_t gamepad_index) {
    if (!binding_modifiers_match(input, binding)) {
      return false;
    }
    if (const auto* key = std::get_if<Key>(&binding.value); key) {
      return input.just_pressed(*key);
    }
    if (const auto* button = std::get_if<MouseButton>(&binding.value); button) {
      return input.just_pressed(*button);
    }
    if (const auto* gamepad_button = std::get_if<GamepadButton>(&binding.value); gamepad_button) {
      return input.gamepad(gamepad_index).was_just_pressed(*gamepad_button);
    }
    if (const auto* direction = std::get_if<ScrollDirection>(&binding.value); direction) {
      return scroll_matches(input, *direction);
    }
    return false;
  }

  bool
  binding_just_released(const Input& input, const InputBinding& binding, uint32_t gamepad_index) {
    if (!binding_modifiers_match(input, binding)) {
      return false;
    }
    if (const auto* key = std::get_if<Key>(&binding.value); key) {
      return input.just_released(*key);
    }
    if (const auto* button = std::get_if<MouseButton>(&binding.value); button) {
      return input.just_released(*button);
    }
    if (const auto* gamepad_button = std::get_if<GamepadButton>(&binding.value); gamepad_button) {
      return input.gamepad(gamepad_index).was_just_released(*gamepad_button);
    }
    return false;
  }

  std::string trim_ascii(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
      text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
      text.remove_suffix(1);
    }
    return std::string(text);
  }

  std::string modifier_prefix(KeyModifiers modifiers) {
    std::string prefix;
    const auto append = [&](KeyModifiers required, std::string_view label) {
      if (!has_modifier(modifiers, required)) {
        return;
      }
      if (!prefix.empty()) {
        prefix.push_back('+');
      }
      prefix += label;
    };
    append(KeyModifiers::Ctrl, "Ctrl");
    append(KeyModifiers::Alt, "Alt");
    append(KeyModifiers::Shift, "Shift");
    append(KeyModifiers::Super, "Super");
    return prefix;
  }

  std::string binding_to_string(const InputBinding& binding) {
    if (binding.modifiers != KeyModifiers::None) {
      InputChord chord;
      chord.modifiers = binding.modifiers;
      if (const auto* key = std::get_if<Key>(&binding.value); key) {
        chord.trigger = *key;
        return chord_name(chord);
      }
      if (const auto* button = std::get_if<MouseButton>(&binding.value); button) {
        chord.trigger = *button;
        return chord_name(chord);
      }
      if (const auto* direction = std::get_if<ScrollDirection>(&binding.value); direction) {
        chord.trigger = *direction;
        return chord_name(chord);
      }
      if (const auto* gamepad_button = std::get_if<GamepadButton>(&binding.value);
          gamepad_button) {
        const auto prefix = modifier_prefix(binding.modifiers);
        return prefix + "+gamepad:" + std::string(gamepad_button_name(*gamepad_button));
      }
    }
    if (const auto* key = std::get_if<Key>(&binding.value); key) {
      return "key:" + std::string(key_name(*key));
    }
    if (const auto* button = std::get_if<MouseButton>(&binding.value); button) {
      return "mouse:" + std::string(mouse_button_name(*button));
    }
    if (const auto* gamepad_button = std::get_if<GamepadButton>(&binding.value); gamepad_button) {
      return "gamepad:" + std::string(gamepad_button_name(*gamepad_button));
    }
    if (const auto* direction = std::get_if<ScrollDirection>(&binding.value); direction) {
      return "scroll:" + std::string(scroll_direction_name(*direction));
    }
    return {};
  }

  StatusOr<InputBinding> parse_binding_string(std::string_view text) {
    const auto trimmed = trim_ascii(text);
    const auto separator = trimmed.find(':');
    if (separator != std::string::npos) {
      const auto kind = lowercase_ascii(std::string_view(trimmed).substr(0, separator));
      if (
        kind == "key" || kind == "mouse" || kind == "gamepad" || kind == "scroll"
      ) {
        const auto name = trim_ascii(std::string_view(trimmed).substr(separator + 1));
        if (kind == "key") {
          const auto parsed = parse_key(name);
          if (!parsed) {
            return InvalidArgument("unknown key in binding: " + std::string(text));
          }
          return InputBinding::key(*parsed);
        }
        if (kind == "mouse") {
          const auto parsed = parse_mouse_button(name);
          if (!parsed) {
            return InvalidArgument("unknown mouse button in binding: " + std::string(text));
          }
          return InputBinding::mouse(*parsed);
        }
        if (kind == "gamepad") {
          const auto parsed = parse_gamepad_button(name);
          if (!parsed) {
            return InvalidArgument("unknown gamepad button in binding: " + std::string(text));
          }
          return InputBinding::gamepad(*parsed);
        }
        const auto parsed = parse_scroll_direction(name);
        if (!parsed) {
          return InvalidArgument("unknown scroll direction in binding: " + std::string(text));
        }
        InputBinding binding;
        binding.value = *parsed;
        return binding;
      }
    }
    if (const auto tokens = parse_chord_tokens(trimmed); tokens && tokens->key.starts_with("gamepad:")) {
      const auto parsed = parse_gamepad_button(tokens->key.substr(8));
      if (!parsed) {
        return InvalidArgument("unknown gamepad button in binding: " + std::string(text));
      }
      InputBinding binding;
      binding.value = *parsed;
      binding.modifiers = tokens->modifiers;
      return binding;
    }
    const auto chord = parse_chord(trimmed);
    if (!chord) {
      return InvalidArgument("unknown input binding: " + std::string(text));
    }
    return InputBinding::from_chord(*chord);
  }

  Status read_optional_float(const JsonValue& object, std::string_view key, float& out) {
    const auto* value = json_member(object, key);
    if (!value) {
      return Ok();
    }
    if (!value->is_number()) {
      return InvalidArgument("'" + std::string(key) + "' must be a number");
    }
    const double raw = value->get<double>();
    if (
      !std::isfinite(raw) || raw > double(std::numeric_limits<float>::max())
      || raw < double(std::numeric_limits<float>::lowest())
    ) {
      return InvalidArgument("'" + std::string(key) + "' must be a finite number");
    }
    out = static_cast<float>(raw);
    return Ok();
  }

  StatusOr<AxisBinding> parse_axis_binding_string(std::string_view text) {
    const auto separator = text.find(':');
    if (separator == std::string_view::npos) {
      return InvalidArgument("axis binding must be '<kind>:<name>': " + std::string(text));
    }
    const auto kind = lowercase_ascii(text.substr(0, separator));
    const auto name = text.substr(separator + 1);
    if (kind == "axis" || kind == "gamepad_axis") {
      const auto axis = parse_gamepad_axis(name);
      if (!axis) {
        return InvalidArgument("unknown gamepad axis in binding: " + std::string(text));
      }
      return AxisBinding::gamepad_axis(*axis);
    }
    if (kind == "gamepad") {
      if (const auto axis = parse_gamepad_axis(name); axis) {
        return AxisBinding::gamepad_axis(*axis);
      }
    }
    return InvalidArgument("unknown axis binding in: " + std::string(text));
  }

  StatusOr<AxisBinding> parse_axis_binding(const JsonValue& value) {
    if (value.is_string()) {
      return parse_axis_binding_string(value.get<std::string>());
    }
    if (!value.is_object()) {
      return InvalidArgument("axis binding must be an object or string");
    }
    const auto* axis_value = json_member(value, "gamepad_axis");
    if (!axis_value) {
      axis_value = json_member(value, "axis");
    }
    if (axis_value) {
      if (!axis_value->is_string()) {
        return InvalidArgument("axis binding 'axis' must be a string");
      }
      const auto axis = parse_gamepad_axis(axis_value->get<std::string>());
      if (!axis) {
        return InvalidArgument("unknown gamepad axis: " + axis_value->get<std::string>());
      }
      AxisBinding binding = AxisBinding::gamepad_axis(*axis);
      HIERRO_RETURN_IF_ERROR(read_optional_float(value, "scale", binding.scale));
      HIERRO_RETURN_IF_ERROR(read_optional_float(value, "deadzone", binding.deadzone));
      return binding;
    }
    const auto* negative = json_member(value, "negative");
    const auto* positive = json_member(value, "positive");
    if (negative && positive) {
      if (!negative->is_string() || !positive->is_string()) {
        return InvalidArgument("digital_pair requires string 'negative' and 'positive'");
      }
      HIERRO_ASSIGN_OR_RETURN(
        const auto negative_binding,
        parse_binding_string(negative->get<std::string>())
      );
      HIERRO_ASSIGN_OR_RETURN(
        const auto positive_binding,
        parse_binding_string(positive->get<std::string>())
      );
      AxisBinding binding = AxisBinding::digital_pair(negative_binding, positive_binding);
      HIERRO_RETURN_IF_ERROR(read_optional_float(value, "scale", binding.scale));
      return binding;
    }
    return InvalidArgument("axis binding object requires 'axis' or 'negative'/'positive'");
  }

  StatusOr<JsonValue> read_json_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      return IoError("failed to open input map file '" + path.string() + "'");
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!file && !file.eof()) {
      return IoError("failed to read input map file '" + path.string() + "'");
    }
    JsonValue document;
    const auto ec = glz::read<glz::opts {}>(document, text);
    if (ec) {
      std::string message = "failed to parse input map JSON";
      if (!ec.custom_error_message.empty()) {
        message += ": ";
        message += ec.custom_error_message;
      }
      return InvalidArgument(std::move(message));
    }
    return document;
  }

} // namespace

InputMap& InputMap::bind(std::string action, InputBinding binding) {
  this->actions_[std::move(action)].push_back(std::move(binding));
  return *this;
}

InputMap& InputMap::unbind(std::string_view action) {
  if (const auto found = this->actions_.find(action); found != this->actions_.end()) {
    this->actions_.erase(found);
  }
  return *this;
}

InputMap& InputMap::bind_axis(std::string name, AxisBinding binding) {
  this->axes_[std::move(name)].push_back(std::move(binding));
  return *this;
}

InputMap& InputMap::unbind_axis(std::string_view name) {
  if (const auto found = this->axes_.find(name); found != this->axes_.end()) {
    this->axes_.erase(found);
  }
  return *this;
}

void InputMap::clear() {
  this->actions_.clear();
  this->axes_.clear();
}

bool InputMap::pressed(const Input& input, std::string_view action, uint32_t gamepad_index) const {
  const auto found = this->actions_.find(action);
  if (found == this->actions_.end()) {
    return false;
  }
  return std::any_of(found->second.begin(), found->second.end(), [&](const InputBinding& binding) {
    return binding_pressed(input, binding, gamepad_index);
  });
}

bool InputMap::just_pressed(
  const Input& input,
  std::string_view action,
  uint32_t gamepad_index
) const {
  const auto found = this->actions_.find(action);
  if (found == this->actions_.end()) {
    return false;
  }
  return std::any_of(found->second.begin(), found->second.end(), [&](const InputBinding& binding) {
    return binding_just_pressed(input, binding, gamepad_index);
  });
}

bool InputMap::just_released(
  const Input& input,
  std::string_view action,
  uint32_t gamepad_index
) const {
  const auto found = this->actions_.find(action);
  if (found == this->actions_.end()) {
    return false;
  }
  return std::any_of(found->second.begin(), found->second.end(), [&](const InputBinding& binding) {
    return binding_just_released(input, binding, gamepad_index);
  });
}

float InputMap::axis(const Input& input, std::string_view name, uint32_t gamepad_index) const {
  const auto found = this->axes_.find(name);
  if (found == this->axes_.end()) {
    return 0.f;
  }
  float sum = 0.f;
  for (const auto& binding : found->second) {
    if (binding.kind == AxisBinding::Kind::GamepadAxis) {
      sum += input.gamepad(gamepad_index).axis(binding.axis, binding.deadzone) * binding.scale;
      continue;
    }
    const float negative = binding_pressed(input, binding.negative, gamepad_index) ? 1.f : 0.f;
    const float positive = binding_pressed(input, binding.positive, gamepad_index) ? 1.f : 0.f;
    sum += (positive - negative) * binding.scale;
  }
  return std::clamp(sum, -1.f, 1.f);
}

StatusOr<JsonValue> serialize_input_map(const InputMap& map) {
  JsonValue actions(JsonValue::object_t {});
  for (const auto& [name, bindings] : map.actions_) {
    JsonValue::array_t encoded;
    encoded.reserve(bindings.size());
    for (const auto& binding : bindings) {
      encoded.emplace_back(binding_to_string(binding));
    }
    actions[name] = JsonValue(std::move(encoded));
  }
  JsonValue axes(JsonValue::object_t {});
  for (const auto& [name, bindings] : map.axes_) {
    JsonValue::array_t encoded;
    encoded.reserve(bindings.size());
    for (const auto& binding : bindings) {
      JsonValue entry(JsonValue::object_t {});
      if (binding.kind == AxisBinding::Kind::GamepadAxis) {
        entry["type"] = "gamepad_axis";
        entry["axis"] = std::string(gamepad_axis_name(binding.axis));
        entry["scale"] = double(binding.scale);
        entry["deadzone"] = double(binding.deadzone);
      } else {
        entry["type"] = "digital_pair";
        entry["negative"] = binding_to_string(binding.negative);
        entry["positive"] = binding_to_string(binding.positive);
        entry["scale"] = double(binding.scale);
      }
      encoded.emplace_back(std::move(entry));
    }
    axes[name] = JsonValue(std::move(encoded));
  }
  JsonValue document(JsonValue::object_t {});
  document["actions"] = std::move(actions);
  document["axes"] = std::move(axes);
  return document;
}

Status apply_input_map_json(InputMap& map, const JsonValue& document) {
  if (!document.is_object()) {
    return InvalidArgument("input map document must be an object");
  }

  struct ParsedAction {
    std::string name;
    std::vector<InputBinding> bindings;
  };

  struct ParsedAxis {
    std::string name;
    std::vector<AxisBinding> bindings;
  };

  std::vector<ParsedAction> parsed_actions;
  std::vector<ParsedAxis> parsed_axes;

  if (const auto* actions = json_member(document, "actions"); actions) {
    const auto* object = actions->get_if<JsonValue::object_t>();
    if (!object) {
      return InvalidArgument("input map 'actions' must be an object");
    }
    for (const auto& [name, value] : *object) {
      ParsedAction action;
      action.name = name;
      if (value.is_null()) {
        parsed_actions.push_back(std::move(action));
        continue;
      }
      if (value.is_string()) {
        HIERRO_ASSIGN_OR_RETURN(auto binding, parse_binding_string(value.get<std::string>()));
        action.bindings.push_back(std::move(binding));
      } else if (const auto* array = value.get_if<JsonValue::array_t>(); array) {
        action.bindings.reserve(array->size());
        for (const auto& item : *array) {
          if (!item.is_string()) {
            return InvalidArgument("action '" + name + "' bindings must be strings");
          }
          HIERRO_ASSIGN_OR_RETURN(auto binding, parse_binding_string(item.get<std::string>()));
          action.bindings.push_back(std::move(binding));
        }
      } else {
        return InvalidArgument("action '" + name + "' must be a string or string array");
      }
      parsed_actions.push_back(std::move(action));
    }
  }

  if (const auto* axes = json_member(document, "axes"); axes) {
    const auto* object = axes->get_if<JsonValue::object_t>();
    if (!object) {
      return InvalidArgument("input map 'axes' must be an object");
    }
    for (const auto& [name, value] : *object) {
      ParsedAxis axis;
      axis.name = name;
      if (value.is_null()) {
        parsed_axes.push_back(std::move(axis));
        continue;
      }
      if (const auto* array = value.get_if<JsonValue::array_t>(); array) {
        axis.bindings.reserve(array->size());
        for (const auto& item : *array) {
          HIERRO_ASSIGN_OR_RETURN(auto binding, parse_axis_binding(item));
          axis.bindings.push_back(std::move(binding));
        }
      } else {
        HIERRO_ASSIGN_OR_RETURN(auto binding, parse_axis_binding(value));
        axis.bindings.push_back(std::move(binding));
      }
      parsed_axes.push_back(std::move(axis));
    }
  }

  for (auto& action : parsed_actions) {
    map.unbind(action.name);
    for (auto& binding : action.bindings) {
      map.bind(action.name, std::move(binding));
    }
  }
  for (auto& axis : parsed_axes) {
    map.unbind_axis(axis.name);
    for (auto& binding : axis.bindings) {
      map.bind_axis(axis.name, std::move(binding));
    }
  }
  return Ok();
}

Status load_layered_input_map(World& world, const std::filesystem::path& logical_path) {
  if (logical_path.empty()) {
    return InvalidArgument("load_layered_input_map: logical path must not be empty");
  }
  std::vector<std::filesystem::path> layers;
  if (const auto* server = world.try_resource<AssetServer>(); server) {
    layers = server->resolve_layered_paths(logical_path);
    if (layers.empty()) {
      return IoError(
        "load_layered_input_map: no input map found for '" + logical_path.string() + "'"
      );
    }
  } else {
    layers.push_back(logical_path);
  }
  JsonValue merged(JsonValue::object_t {});
  for (const auto& layer : layers) {
    HIERRO_ASSIGN_OR_RETURN(auto document, read_json_file(layer));
    merge_json(merged, document);
  }
  InputMap next;
  HIERRO_RETURN_IF_ERROR(apply_input_map_json(next, merged));
  if (auto* existing = world.try_resource<InputMap>(); existing) {
    *existing = std::move(next);
  } else {
    world.insert_resource<InputMap>(std::move(next));
  }
  return Ok();
}

} // namespace hierro
