#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/ipc/server.hpp"
#include <cmath>
#include <cstdint>
#include <glaze/json/generic.hpp>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hierro::ipc_json {

inline const IpcJson* member(const IpcJson& value, std::string_view key) {
  const auto* object = value.get_if<IpcJson::object_t>();
  if (!object) {
    return nullptr;
  }
  const auto found = object->find(key);
  return found == object->end() ? nullptr : &found->second;
}

inline std::optional<uint32_t> uint32(const IpcJson& value) {
  if (!value.is_number()) {
    return std::nullopt;
  }
  const double raw = value.get<double>();
  if (
    !std::isfinite(raw) || raw < 0.0
    || raw > double(std::numeric_limits<uint32_t>::max())
    || std::floor(raw) != raw
  ) {
    return std::nullopt;
  }
  return static_cast<uint32_t>(raw);
}

inline StatusOr<std::string> required_string(const IpcJson& params, std::string_view key) {
  const auto* value = member(params, key);
  if (!value || !value->is_string()) {
    return InvalidArgument("missing string parameter '" + std::string(key) + "'");
  }
  return value->get<std::string>();
}

inline StatusOr<std::optional<std::string>>
optional_string(const IpcJson& params, std::string_view key) {
  const auto* value = member(params, key);
  if (!value) {
    return std::optional<std::string> {};
  }
  if (!value->is_string()) {
    return InvalidArgument("'" + std::string(key) + "' must be a string");
  }
  return std::optional<std::string> { value->get<std::string>() };
}

inline StatusOr<std::optional<bool>> optional_bool(const IpcJson& params, std::string_view key) {
  const auto* value = member(params, key);
  if (!value) {
    return std::optional<bool> {};
  }
  if (!value->is_boolean()) {
    return InvalidArgument("'" + std::string(key) + "' must be a boolean");
  }
  return std::optional<bool> { value->get<bool>() };
}

inline StatusOr<float> finite_float(const IpcJson& value, std::string_view key) {
  if (!value.is_number()) {
    return InvalidArgument("'" + std::string(key) + "' must be a number");
  }
  const double raw = value.get<double>();
  if (
    !std::isfinite(raw) || raw > double(std::numeric_limits<float>::max())
    || raw < double(std::numeric_limits<float>::lowest())
  ) {
    return InvalidArgument("'" + std::string(key) + "' must be a finite number");
  }
  return static_cast<float>(raw);
}

inline StatusOr<std::optional<float>> optional_float(const IpcJson& params, std::string_view key) {
  const auto* value = member(params, key);
  if (!value) {
    return std::optional<float> {};
  }
  HIERRO_ASSIGN_OR_RETURN(const auto parsed, finite_float(*value, key));
  return std::optional<float> { parsed };
}

inline StatusOr<std::optional<float>>
optional_positive_float(const IpcJson& params, std::string_view key, bool allow_null = false) {
  const auto* value = member(params, key);
  if (!value) {
    return std::optional<float> {};
  }
  if (value->is_null()) {
    if (allow_null) {
      return std::optional<float> {};
    }
    return InvalidArgument("'" + std::string(key) + "' must be a positive number");
  }
  HIERRO_ASSIGN_OR_RETURN(auto parsed, optional_float(params, key));
  if (!parsed || *parsed <= 0.f) {
    return InvalidArgument("'" + std::string(key) + "' must be a positive finite number");
  }
  return parsed;
}

inline StatusOr<std::vector<std::string>>
string_list(const IpcJson& params, std::string_view key, bool required = true) {
  const auto* value = member(params, key);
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
  std::vector<std::string> result;
  result.reserve(array->size());
  for (const auto& item : *array) {
    if (!item.is_string()) {
      return InvalidArgument("'" + std::string(key) + "' must contain only strings");
    }
    result.push_back(item.get<std::string>());
  }
  return result;
}

inline IpcJson string_array(const std::vector<std::string>& values) {
  IpcJson::array_t array;
  array.reserve(values.size());
  for (const auto& value : values) {
    array.emplace_back(value);
  }
  return IpcJson(std::move(array));
}

} // namespace hierro::ipc_json
