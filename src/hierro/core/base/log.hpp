#pragma once

#include "hierro/core/base/format.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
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
    template<LogLevel Level, typename... Args>
    inline void emit(std::string_view tag, std::string_view fmt, const Args&... args) {
      if (!should_log(Level, tag)) {
        return;
      }
      const std::string message = hierro::format(fmt, args...);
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
