#pragma once

#include "hierro/core/plugin.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef HIERRO_ENABLE_DEBUG_TOOLS
  #define HIERRO_ENABLE_DEBUG_TOOLS 1
#endif

namespace hierro {

enum class LogLevel : uint8_t {
  Trace = 0,
  Debug = 1,
  Info = 2,
  Warn = 3,
  Error = 4,
  Off = 5,
};

struct LogConfig {
  LogLevel default_level = LogLevel::Info;
  std::string filter {};
  std::filesystem::path file_path {};
  size_t max_file_size = 5 * 1024 * 1024;
  size_t max_files = 3;
  size_t history_capacity = 512;
};

struct LogEntry {
  LogLevel level = LogLevel::Info;
  std::string tag {};
  std::string message {};
  std::chrono::system_clock::time_point timestamp {};
};

namespace log {

  // Applies configuration and rebuilds the sink set. Existing history is kept
  // when only levels, filters, or file settings change.
  void configure(const LogConfig& config);

  // True when the active default/module filter would accept the entry.
  bool should_log(LogLevel level, std::string_view tag);

  // Low-level entry point used by the formatting helpers below. The module
  // filter is applied before anything reaches the console, file, or ring sinks.
  void write(LogLevel level, std::string_view tag, std::string_view message);

  std::string_view level_name(LogLevel level);

  std::vector<LogEntry> recent_entries();
  void clear_history();

  namespace detail {

    template<typename T>
    inline void append_integer(std::string& out, T value, std::string_view spec) {
      std::ostringstream stream;
      const bool hex =
        spec.find('x') != std::string_view::npos || spec.find('X') != std::string_view::npos;
      const bool octal = spec.find('o') != std::string_view::npos;
      const bool binary = spec.find('b') != std::string_view::npos;
      if (hex) {
        stream << std::hex;
        if (spec.find('X') != std::string_view::npos) {
          stream << std::uppercase;
        }
        stream << static_cast<std::uint64_t>(value);
      } else if (octal) {
        stream << std::oct << static_cast<std::uint64_t>(value);
      } else if (binary) {
        std::string digits;
        auto remaining = static_cast<std::uint64_t>(value);
        do {
          digits.push_back((remaining & 1u) ? '1' : '0');
          remaining >>= 1u;
        } while (remaining != 0);
        out.append(digits.rbegin(), digits.rend());
        return;
      } else {
        if constexpr (std::is_signed_v<T>) {
          stream << static_cast<std::int64_t>(value);
        } else {
          stream << static_cast<std::uint64_t>(value);
        }
      }
      out += stream.str();
    }

    inline void
    append_floating(std::string& out, long double value, bool is_float, std::string_view spec) {
      char buffer[128];
      const int precision = is_float ? 9 : 17;
      char conversion = 'g';
      if (spec.find('f') != std::string_view::npos) {
        conversion = 'f';
      } else if (spec.find('e') != std::string_view::npos) {
        conversion = 'e';
      } else if (spec.find('E') != std::string_view::npos) {
        conversion = 'E';
      }
      char fmt[8];
      std::snprintf(fmt, sizeof(fmt), "%%.%d%c", precision, conversion);
      const int written = std::snprintf(buffer, sizeof(buffer), fmt, static_cast<double>(value));
      if (written > 0) {
        out.append(
          buffer,
          static_cast<size_t>(written) < sizeof(buffer) ? static_cast<size_t>(written)
                                                        : sizeof(buffer) - 1
        );
      }
    }

    template<typename T>
    inline void append_value(std::string& out, T&& value, std::string_view spec) {
      using U = std::remove_cvref_t<T>;
      if constexpr (std::is_same_v<U, std::string>) {
        out += value;
      } else if constexpr (std::is_same_v<U, std::string_view>) {
        out.append(value.data(), value.size());
      } else if constexpr (std::is_same_v<U, const char*> || std::is_same_v<U, char*>) {
        out += value ? value : "<null>";
      } else if constexpr (
        std::is_array_v<U> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<U>>, char>
      ) {
        out += value;
      } else if constexpr (std::is_same_v<U, char>) {
        out.push_back(value);
      } else if constexpr (std::is_same_v<U, bool>) {
        out += value ? "true" : "false";
      } else if constexpr (std::is_enum_v<U>) {
        append_value(out, static_cast<std::underlying_type_t<U>>(value), spec);
      } else if constexpr (std::is_integral_v<U>) {
        append_integer(out, value, spec);
      } else if constexpr (std::is_floating_point_v<U>) {
        append_floating(out, static_cast<long double>(value), std::is_same_v<U, float>, spec);
      } else {
        std::ostringstream stream;
        stream << std::forward<T>(value);
        out += stream.str();
      }
    }

    inline void format_into(std::string& out, std::string_view fmt) {
      for (size_t i = 0; i < fmt.size();) {
        if (fmt[i] == '{' && i + 1 < fmt.size() && fmt[i + 1] == '{') {
          out.push_back('{');
          i += 2;
        } else if (fmt[i] == '}' && i + 1 < fmt.size() && fmt[i + 1] == '}') {
          out.push_back('}');
          i += 2;
        } else {
          out.push_back(fmt[i]);
          ++i;
        }
      }
    }

    template<typename T, typename... Rest>
    inline void format_into(std::string& out, std::string_view fmt, T&& value, Rest&&... rest) {
      for (size_t i = 0; i < fmt.size();) {
        const char ch = fmt[i];
        if (ch == '{' && i + 1 < fmt.size() && fmt[i + 1] == '{') {
          out.push_back('{');
          i += 2;
          continue;
        }
        if (ch == '}' && i + 1 < fmt.size() && fmt[i + 1] == '}') {
          out.push_back('}');
          i += 2;
          continue;
        }
        if (ch == '{') {
          const auto close = fmt.find('}', i + 1);
          if (close == std::string_view::npos) {
            out.append(fmt.substr(i));
            return;
          }
          const auto spec = fmt.substr(i + 1, close - i - 1);
          append_value(out, std::forward<T>(value), spec);
          format_into(out, fmt.substr(close + 1), std::forward<Rest>(rest)...);
          return;
        }
        out.push_back(ch);
        ++i;
      }
      // Extra arguments are ignored instead of throwing under -fno-exceptions.
    }

    template<typename... Args>
    inline std::string format_message(std::string_view fmt, Args&&... args) {
      std::string message;
      message.reserve(fmt.size() + 32);
      format_into(message, fmt, std::forward<Args>(args)...);
      return message;
    }

    template<LogLevel Level, typename... Args>
    inline void emit(std::string_view tag, std::string_view fmt, Args&&... args) {
      if (!should_log(Level, tag)) {
        return;
      }
      auto message = format_message(fmt, std::forward<Args>(args)...);
      write(Level, tag, message);
    }

  } // namespace detail

  template<typename... Args>
  inline void trace(std::string_view tag, std::string_view fmt, Args&&... args) {
    detail::emit<LogLevel::Trace>(tag, fmt, std::forward<Args>(args)...);
  }

  template<typename... Args>
  inline void debug(std::string_view tag, std::string_view fmt, Args&&... args) {
    detail::emit<LogLevel::Debug>(tag, fmt, std::forward<Args>(args)...);
  }

  template<typename... Args>
  inline void info(std::string_view tag, std::string_view fmt, Args&&... args) {
    detail::emit<LogLevel::Info>(tag, fmt, std::forward<Args>(args)...);
  }

  template<typename... Args>
  inline void warn(std::string_view tag, std::string_view fmt, Args&&... args) {
    detail::emit<LogLevel::Warn>(tag, fmt, std::forward<Args>(args)...);
  }

  template<typename... Args>
  inline void error(std::string_view tag, std::string_view fmt, Args&&... args) {
    detail::emit<LogLevel::Error>(tag, fmt, std::forward<Args>(args)...);
  }

} // namespace log

class App;

class LogPlugin final: public Plugin {
public:
  LogPlugin() = default;

  explicit LogPlugin(LogConfig config) : config_(std::move(config)) {}

  std::string_view name() const override {
    return "log";
  }

  hierro::Status build(App& app) override;

  void configure(LogConfig config) {
    this->config_ = std::move(config);
  }

  const LogConfig& config() const {
    return this->config_;
  }

private:
  LogConfig config_ {};
};

} // namespace hierro

#if HIERRO_ENABLE_DEBUG_TOOLS
  #define HIERRO_LOG_TRACE(tag, ...) ::hierro::log::trace((tag), __VA_ARGS__)
  #define HIERRO_LOG_DEBUG(tag, ...) ::hierro::log::debug((tag), __VA_ARGS__)
  #define HIERRO_LOG_INFO(tag, ...) ::hierro::log::info((tag), __VA_ARGS__)
  #define HIERRO_LOG_WARN(tag, ...) ::hierro::log::warn((tag), __VA_ARGS__)
  #define HIERRO_LOG_ERROR(tag, ...) ::hierro::log::error((tag), __VA_ARGS__)
#else
  #define HIERRO_LOG_TRACE(tag, ...) ((void)0)
  #define HIERRO_LOG_DEBUG(tag, ...) ((void)0)
  #define HIERRO_LOG_INFO(tag, ...) ::hierro::log::info((tag), __VA_ARGS__)
  #define HIERRO_LOG_WARN(tag, ...) ::hierro::log::warn((tag), __VA_ARGS__)
  #define HIERRO_LOG_ERROR(tag, ...) ::hierro::log::error((tag), __VA_ARGS__)
#endif
