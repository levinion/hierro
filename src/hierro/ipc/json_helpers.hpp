#pragma once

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

inline IpcJson string_array(const std::vector<std::string>& values) {
  IpcJson::array_t array;
  array.reserve(values.size());
  for (const auto& value : values) {
    array.emplace_back(value);
  }
  return IpcJson(std::move(array));
}

} // namespace hierro::ipc_json
