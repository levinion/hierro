#pragma once

#include "hierro/core/base/status.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>

namespace hierro {

// Small, exception-free TOML configuration store. The parser implementation
// is private to config.cpp; this public header intentionally exposes no
// third-party types.
class ConfigFile {
public:
  ConfigFile() = default;

  static hierro::StatusOr<ConfigFile> load(const std::filesystem::path& path);
  static hierro::StatusOr<ConfigFile> parse(std::string_view toml_text);

  hierro::Status save(const std::filesystem::path& path) const;
  std::string serialize() const;

  bool get_bool(std::string_view section, std::string_view key, bool fallback = false) const;
  int64_t get_int(std::string_view section, std::string_view key, int64_t fallback = 0) const;
  float get_float(std::string_view section, std::string_view key, float fallback = 0.f) const;
  std::string
  get_string(std::string_view section, std::string_view key, std::string_view fallback = {}) const;

  void set_bool(std::string_view section, std::string_view key, bool value);
  void set_int(std::string_view section, std::string_view key, int64_t value);
  void set_float(std::string_view section, std::string_view key, float value);
  void set_string(std::string_view section, std::string_view key, std::string_view value);

  bool contains(std::string_view section, std::string_view key) const;
  void erase(std::string_view section, std::string_view key);

private:
  using Value = std::variant<bool, int64_t, double, std::string>;
  using Section = std::map<std::string, Value, std::less<>>;

  std::map<std::string, Section, std::less<>> sections_;

  const Value* find_value(std::string_view section, std::string_view key) const;
};

} // namespace hierro
