#pragma once

#include <vector>
#include <string>
#include <fstream>
#include <absl/status/statusor.h>

namespace hierro {

[[maybe_unused]] static absl::StatusOr<std::vector<char>>
read_to_bytes(const std::string& filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);

  if (!file.is_open()) {
    return absl::InternalError("failed to open file: " + filename);
  }

  auto size = file.tellg();
  if (size < 0) {
    return absl::InternalError("failed to stat file: " + filename);
  }
  if (size == 0) {
    return absl::InternalError("empty file: " + filename);
  }
  std::vector<char> buffer(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), buffer.size());
  if (!file) {
    return absl::InternalError("failed to read file: " + filename);
  }
  file.close();

  return buffer;
}

} // namespace hierro
