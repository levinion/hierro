#include "hierro/core/asset/config.hpp"
#include <tomlc17.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <system_error>

namespace hierro {
namespace {
  bool simple_key(std::string_view key) {
    if (key.empty()) {
      return false;
    }
    for (const unsigned char c : key) {
      if (!(std::isalnum(c) || c == '_' || c == '-')) {
        return false;
      }
    }
    return true;
  }

  std::string escape_string(std::string_view value) {
    std::string result;
    result.reserve(value.size() + 2);
    result.push_back('"');
    constexpr char hex[] = "0123456789abcdef";
    for (const unsigned char c : value) {
      switch (c) {
        case '\\':
          result += "\\\\";
          break;
        case '"':
          result += "\\\"";
          break;
        case '\n':
          result += "\\n";
          break;
        case '\r':
          result += "\\r";
          break;
        case '\t':
          result += "\\t";
          break;
        default:
          if (c < 0x20u) {
            result += "\\u00";
            result.push_back(hex[c >> 4u]);
            result.push_back(hex[c & 0x0fu]);
          } else {
            result.push_back(static_cast<char>(c));
          }
          break;
      }
    }
    result.push_back('"');
    return result;
  }

  std::string format_key(std::string_view key) {
    return simple_key(key) ? std::string(key) : escape_string(key);
  }

  std::string format_section(std::string_view section) {
    std::string result;
    size_t begin = 0;
    while (true) {
      const size_t end = section.find('.', begin);
      if (!result.empty()) {
        result.push_back('.');
      }
      result +=
        format_key(section.substr(begin, end == std::string_view::npos ? end : end - begin));
      if (end == std::string_view::npos) {
        break;
      }
      begin = end + 1;
    }
    return result;
  }

  std::string format_float(double value) {
    if (std::isnan(value)) {
      return "nan";
    }
    if (std::isinf(value)) {
      return value < 0.0 ? "-inf" : "inf";
    }
    std::array<char, 64> buffer {};
    const auto result = std::to_chars(
      buffer.data(),
      buffer.data() + buffer.size(),
      value,
      std::chars_format::general,
      std::numeric_limits<double>::max_digits10
    );
    if (result.ec != std::errc {}) {
      return "0.0";
    }
    std::string text(buffer.data(), result.ptr);
    if (text.find_first_of(".eE") == std::string::npos) {
      text += ".0";
    }
    return text;
  }

} // namespace

const ConfigFile::Value*
ConfigFile::find_value(std::string_view section, std::string_view key) const {
  const auto section_it = this->sections_.find(section);
  if (section_it == this->sections_.end()) {
    return nullptr;
  }
  const auto value_it = section_it->second.find(key);
  return value_it == section_it->second.end() ? nullptr : &value_it->second;
}

hierro::StatusOr<ConfigFile> ConfigFile::parse(std::string_view toml_text) {
  if (toml_text.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return hierro::InvalidArgument("ConfigFile::parse: TOML text is too large");
  }
  const char empty = '\0';
  toml_result_t result =
    toml_parse(toml_text.empty() ? &empty : toml_text.data(), static_cast<int>(toml_text.size()));
  if (!result.ok) {
    std::string message = result.errmsg;
    toml_free(result);
    return hierro::InvalidArgument("ConfigFile::parse: " + message);
  }

  ConfigFile config;
  const auto import_table =
    [&](auto&& self, const toml_datum_t& table, const std::string& prefix) -> hierro::Status {
    if (table.type != TOML_TABLE) {
      return hierro::InvalidArgument("ConfigFile::parse: root is not a TOML table");
    }
    for (int32_t i = 0; i < table.u.tab.size; ++i) {
      const char* key_ptr = table.u.tab.key[i];
      const int key_len = table.u.tab.len[i];
      if (!key_ptr || key_len < 0) {
        continue;
      }
      const std::string key(key_ptr, static_cast<size_t>(key_len));
      const toml_datum_t& value = table.u.tab.value[i];
      if (value.type == TOML_TABLE) {
        const std::string nested = prefix.empty() ? key : prefix + "." + key;
        HIERRO_RETURN_IF_ERROR(self(self, value, nested));
        continue;
      }
      switch (value.type) {
        case TOML_STRING:
          config.set_string(
            prefix,
            key,
            std::string_view(value.u.str.ptr, static_cast<size_t>(value.u.str.len))
          );
          break;
        case TOML_BOOLEAN:
          config.set_bool(prefix, key, value.u.boolean);
          break;
        case TOML_INT64:
          config.set_int(prefix, key, value.u.int64);
          break;
        case TOML_FP64:
          config.set_float(prefix, key, static_cast<float>(value.u.fp64));
          break;
        default:
          return hierro::InvalidArgument(
            "ConfigFile::parse: unsupported TOML value at line " + std::to_string(value.lineno)
          );
      }
    }
    return hierro::Ok();
  };

  const auto status = import_table(import_table, result.toptab, "");
  toml_free(result);
  if (!status) {
    return std::unexpected(status.error());
  }
  return config;
}

hierro::StatusOr<ConfigFile> ConfigFile::load(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    return hierro::IoError("ConfigFile::load: failed to open " + path.string());
  }
  std::string text {
    std::istreambuf_iterator<char>(file),
    std::istreambuf_iterator<char>(),
  };
  if (!file.good() && !file.eof()) {
    return hierro::IoError("ConfigFile::load: failed to read " + path.string());
  }
  return ConfigFile::parse(text);
}

hierro::Status ConfigFile::save(const std::filesystem::path& path) const {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file.is_open()) {
    return hierro::IoError("ConfigFile::save: failed to open " + path.string());
  }
  const std::string text = this->serialize();
  file.write(text.data(), static_cast<std::streamsize>(text.size()));
  if (!file.good()) {
    return hierro::IoError("ConfigFile::save: failed to write " + path.string());
  }
  return hierro::Ok();
}

std::string ConfigFile::serialize() const {
  const auto format_value = [](const Value& value) {
    if (const auto* boolean = std::get_if<bool>(&value); boolean) {
      return *boolean ? std::string("true") : std::string("false");
    }
    if (const auto* integer = std::get_if<int64_t>(&value); integer) {
      return std::to_string(*integer);
    }
    if (const auto* real = std::get_if<double>(&value); real) {
      return format_float(*real);
    }
    if (const auto* string = std::get_if<std::string>(&value); string) {
      return escape_string(*string);
    }
    return std::string("\"\"");
  };
  std::string result;
  const auto root = this->sections_.find("");
  if (root != this->sections_.end()) {
    for (const auto& [key, value] : root->second) {
      result += format_key(key) + " = " + format_value(value) + "\n";
    }
  }
  for (const auto& [section, values] : this->sections_) {
    if (section.empty()) {
      continue;
    }
    if (!result.empty()) {
      result += "\n";
    }
    result += "[" + format_section(section) + "]\n";
    for (const auto& [key, value] : values) {
      result += format_key(key) + " = " + format_value(value) + "\n";
    }
  }
  return result;
}

bool ConfigFile::get_bool(std::string_view section, std::string_view key, bool fallback) const {
  const auto* value = this->find_value(section, key);
  const auto* result = value ? std::get_if<bool>(value) : nullptr;
  return result ? *result : fallback;
}

int64_t
ConfigFile::get_int(std::string_view section, std::string_view key, int64_t fallback) const {
  const auto* value = this->find_value(section, key);
  const auto* result = value ? std::get_if<int64_t>(value) : nullptr;
  return result ? *result : fallback;
}

float ConfigFile::get_float(std::string_view section, std::string_view key, float fallback) const {
  const auto* value = this->find_value(section, key);
  const auto* result = value ? std::get_if<double>(value) : nullptr;
  return result ? static_cast<float>(*result) : fallback;
}

std::string ConfigFile::get_string(
  std::string_view section,
  std::string_view key,
  std::string_view fallback
) const {
  const auto* value = this->find_value(section, key);
  const auto* result = value ? std::get_if<std::string>(value) : nullptr;
  return result ? *result : std::string(fallback);
}

void ConfigFile::set_bool(std::string_view section, std::string_view key, bool value) {
  this->sections_[std::string(section)][std::string(key)] = value;
}

void ConfigFile::set_int(std::string_view section, std::string_view key, int64_t value) {
  this->sections_[std::string(section)][std::string(key)] = value;
}

void ConfigFile::set_float(std::string_view section, std::string_view key, float value) {
  this->sections_[std::string(section)][std::string(key)] = static_cast<double>(value);
}

void ConfigFile::set_string(
  std::string_view section,
  std::string_view key,
  std::string_view value
) {
  this->sections_[std::string(section)][std::string(key)] = std::string(value);
}

bool ConfigFile::contains(std::string_view section, std::string_view key) const {
  return this->find_value(section, key) != nullptr;
}

void ConfigFile::erase(std::string_view section, std::string_view key) {
  const auto section_it = this->sections_.find(section);
  if (section_it == this->sections_.end()) {
    return;
  }
  section_it->second.erase(std::string(key));
  if (section_it->second.empty()) {
    this->sections_.erase(section_it);
  }
}

} // namespace hierro
