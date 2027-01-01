#pragma once

#include <filesystem>
#include <vector>
#include <string>
#include <fstream>
#include "hierro/core/base/status.hpp"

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

// Unlike read_to_bytes, an empty file is valid content (for example an empty
// config, JSON document or script) and returns an empty string.
[[maybe_unused]] inline hierro::StatusOr<std::string>
read_to_string(const std::filesystem::path& filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);

  if (!file.is_open()) {
    return hierro::IoError("failed to open file: " + filename.string());
  }

  const auto size = file.tellg();
  if (size < 0) {
    return hierro::IoError("failed to stat file: " + filename.string());
  }
  std::string contents(static_cast<size_t>(size), '\0');
  if (size > 0) {
    file.seekg(0, std::ios::beg);
    file.read(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!file) {
      return hierro::IoError("failed to read file: " + filename.string());
    }
  }
  file.close();

  return contents;
}

} // namespace hierro
