#pragma once

#include <filesystem>
#include <vector>
#include <string>
#include <fstream>
#include "hierro/core/status.hpp"

namespace hierro {

[[maybe_unused]] inline hierro::StatusOr<std::vector<char>>
read_to_bytes(const std::filesystem::path& filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);

  if (!file.is_open()) {
    return hierro::IoError("failed to open file: " + filename.string());
  }

  auto size = file.tellg();
  if (size < 0) {
    return hierro::IoError("failed to stat file: " + filename.string());
  }
  if (size == 0) {
    return hierro::IoError("empty file: " + filename.string());
  }
  std::vector<char> buffer(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), buffer.size());
  if (!file) {
    return hierro::IoError("failed to read file: " + filename.string());
  }
  file.close();

  return buffer;
}

} // namespace hierro
