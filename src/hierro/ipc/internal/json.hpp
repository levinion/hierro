#pragma once

#include "hierro/ipc/server.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hierro::ipc_detail {

inline constexpr std::size_t max_line_size = 1024 * 1024;

inline std::optional<uint64_t> json_id(const IpcJson& value) {
  if (value.is_number()) {
    const auto id = value.get<double>();
    if (id >= 0 && id <= static_cast<double>(UINT64_MAX)) {
      return static_cast<uint64_t>(id);
    }
  }
  return {};
}

bool parse_generic_json(std::string_view input, IpcJson& value);
std::string stringify_generic_json(const IpcJson& value);
const IpcJson* object_member(const IpcJson& value, std::string_view key);

} // namespace hierro::ipc_detail
