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
    return absl::InternalError("failed to open file!");
  }

  std::vector<char> buffer(file.tellg());
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), buffer.size());
  file.close();

  return buffer;
}

} // namespace hierro
