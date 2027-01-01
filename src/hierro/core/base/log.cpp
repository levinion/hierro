#include "hierro/core/base/log.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include <spdlog/details/log_msg.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hierro::log {
namespace {

  constexpr const char* kLogPattern = "[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [%n] %v";

  spdlog::level::level_enum to_spdlog(LogLevel level) {
    switch (level) {
      case LogLevel::Trace:
        return spdlog::level::trace;
      case LogLevel::Debug:
        return spdlog::level::debug;
      case LogLevel::Info:
        return spdlog::level::info;
      case LogLevel::Warn:
        return spdlog::level::warn;
      case LogLevel::Error:
        return spdlog::level::err;
      case LogLevel::Off:
        return spdlog::level::off;
    }
    return spdlog::level::info;
  }

  LogLevel from_spdlog(spdlog::level::level_enum level) {
    switch (level) {
      case spdlog::level::trace:
        return LogLevel::Trace;
      case spdlog::level::debug:
        return LogLevel::Debug;
      case spdlog::level::info:
        return LogLevel::Info;
      case spdlog::level::warn:
        return LogLevel::Warn;
      case spdlog::level::err:
      case spdlog::level::critical:
        return LogLevel::Error;
      case spdlog::level::off:
      case spdlog::level::n_levels:
        return LogLevel::Off;
    }
    return LogLevel::Info;
  }

  std::string_view trim(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())) != 0) {
      value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
      value.remove_suffix(1);
    }
    return value;
  }

  std::string lowercase(std::string_view value) {
    std::string result;
    result.reserve(value.size());
    for (const char ch : value) {
      result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return result;
  }

  std::optional<LogLevel> parse_level(std::string_view value) {
    const auto normalized = lowercase(trim(value));
    if (normalized == "trace") {
      return LogLevel::Trace;
    }
    if (normalized == "debug") {
      return LogLevel::Debug;
    }
    if (normalized == "info") {
      return LogLevel::Info;
    }
    if (normalized == "warn" || normalized == "warning") {
      return LogLevel::Warn;
    }
    if (normalized == "error" || normalized == "err") {
      return LogLevel::Error;
    }
    if (normalized == "off" || normalized == "none") {
      return LogLevel::Off;
    }
    return std::nullopt;
  }

  struct Filter {
    LogLevel default_level = LogLevel::Info;
    std::map<std::string, LogLevel, std::less<>> modules {};

    bool allows(LogLevel level, std::string_view tag) const {
      if (level == LogLevel::Off) {
        return false;
      }
      const auto found = this->modules.find(tag);
      const LogLevel threshold = found == this->modules.end() ? this->default_level : found->second;
      return threshold != LogLevel::Off && level >= threshold;
    }
  };

  Filter parse_filter(std::string_view expression, LogLevel fallback) {
    Filter filter;
    filter.default_level = fallback;
    if (expression.empty()) {
      return filter;
    }

    size_t start = 0;
    while (start <= expression.size()) {
      const auto comma = expression.find(',', start);
      const auto token = trim(expression.substr(
        start,
        comma == std::string_view::npos ? std::string_view::npos : comma - start
      ));
      if (!token.empty()) {
        const auto equals = token.find('=');
        if (equals == std::string_view::npos) {
          if (const auto level = parse_level(token); level) {
            filter.default_level = *level;
          }
        } else {
          const auto module = trim(token.substr(0, equals));
          const auto level = parse_level(token.substr(equals + 1));
          if (!module.empty() && level) {
            if (module == "*" || module == "default") {
              filter.default_level = *level;
            } else {
              filter.modules[std::string(module)] = *level;
            }
          }
        }
      }
      if (comma == std::string_view::npos) {
        break;
      }
      start = comma + 1;
    }
    return filter;
  }

  std::string environment_filter() {
    const char* value = std::getenv("HIERRO_LOG");
    return value ? std::string(value) : std::string {};
  }

  class MemoryRingSink final: public spdlog::sinks::base_sink<std::mutex> {
  public:
    explicit MemoryRingSink(size_t capacity) : capacity_(capacity) {}

    std::vector<LogEntry> entries() {
      std::lock_guard<std::mutex> lock(this->mutex_);
      return std::vector<LogEntry>(this->entries_.begin(), this->entries_.end());
    }

    void clear() {
      std::lock_guard<std::mutex> lock(this->mutex_);
      this->entries_.clear();
    }

    void set_capacity(size_t capacity) {
      std::lock_guard<std::mutex> lock(this->mutex_);
      this->capacity_ = capacity;
      this->trim_locked();
    }

  protected:
    void sink_it_(const spdlog::details::log_msg& message) override {
      if (this->capacity_ == 0) {
        return;
      }
      LogEntry entry;
      entry.level = from_spdlog(message.level);
      entry.tag.assign(message.logger_name.data(), message.logger_name.size());
      entry.message.assign(message.payload.data(), message.payload.size());
      entry.timestamp = std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
          message.time.time_since_epoch()
        )
      );
      this->entries_.push_back(std::move(entry));
      this->trim_locked();
    }

    void flush_() override {}

  private:
    void trim_locked() {
      while (this->entries_.size() > this->capacity_) {
        this->entries_.pop_front();
      }
    }

    size_t capacity_ = 0;
    std::deque<LogEntry> entries_ {};
  };

  class State {
  public:
    State() : ring_sink_(std::make_shared<MemoryRingSink>(LogConfig {}.history_capacity)) {
      std::lock_guard<std::mutex> lock(this->mutex_);
      this->apply_locked(LogConfig {});
    }

    void configure(const LogConfig& config) {
      std::lock_guard<std::mutex> lock(this->mutex_);
      this->apply_locked(config);
    }

    bool should_log(LogLevel level, std::string_view tag) const {
      std::lock_guard<std::mutex> lock(this->mutex_);
      return this->filter_.allows(level, tag);
    }

    void write(LogLevel level, std::string_view tag, std::string_view message) {
      if (level == LogLevel::Off) {
        return;
      }
      std::lock_guard<std::mutex> lock(this->mutex_);
      if (!this->filter_.allows(level, tag)) {
        return;
      }
      auto& logger = this->logger_locked(tag);
      logger.log(to_spdlog(level), spdlog::string_view_t(message.data(), message.size()));
    }

    std::vector<LogEntry> recent_entries() const {
      return this->ring_sink_->entries();
    }

    void clear_history() {
      this->ring_sink_->clear();
    }

  private:
    void apply_locked(const LogConfig& config) {
      const auto environment = environment_filter();
      this->filter_ =
        parse_filter(environment.empty() ? config.filter : environment, config.default_level);

      this->ring_sink_->set_capacity(config.history_capacity);

      std::vector<std::shared_ptr<spdlog::sinks::sink>> sinks;
      sinks.reserve(3);

      auto console = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
      console->set_pattern(kLogPattern);
      sinks.push_back(std::move(console));

      if (!config.file_path.empty()) {
        std::error_code error;
        if (config.file_path.has_parent_path()) {
          std::filesystem::create_directories(config.file_path.parent_path(), error);
        }
        const auto filename = config.file_path.string();
        if (config.max_files > 1) {
          auto file = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
            filename,
            std::max<size_t>(config.max_file_size, 1024),
            std::max<size_t>(config.max_files, 1)
          );
          file->set_pattern(kLogPattern);
          sinks.push_back(std::move(file));
        } else {
          auto file = std::make_shared<spdlog::sinks::basic_file_sink_mt>(filename, false);
          file->set_pattern(kLogPattern);
          sinks.push_back(std::move(file));
        }
      }

      sinks.push_back(this->ring_sink_);

      this->sinks_ = std::move(sinks);
      this->loggers_.clear();
    }

    spdlog::logger& logger_locked(std::string_view tag) {
      const auto found = this->loggers_.find(tag);
      if (found != this->loggers_.end()) {
        return *found->second;
      }
      auto logger = std::make_shared<spdlog::logger>(
        std::string(tag),
        this->sinks_.begin(),
        this->sinks_.end()
      );
      logger->set_level(spdlog::level::trace);
      logger->flush_on(spdlog::level::err);
      auto [inserted, ok] = this->loggers_.emplace(std::string(tag), std::move(logger));
      (void)ok;
      return *inserted->second;
    }

    mutable std::mutex mutex_;
    Filter filter_ {};
    std::shared_ptr<MemoryRingSink> ring_sink_;
    std::vector<std::shared_ptr<spdlog::sinks::sink>> sinks_;
    std::map<std::string, std::shared_ptr<spdlog::logger>, std::less<>> loggers_;
  };

  State& state() {
    static State instance;
    return instance;
  }

#if HIERRO_ENABLE_DEBUG_TOOLS
  std::string format_entry(const LogEntry& entry) {
    const auto time = std::chrono::system_clock::to_time_t(entry.timestamp);
    std::tm local {};
  #ifdef _WIN32
    localtime_s(&local, &time);
  #else
    localtime_r(&time, &local);
  #endif
    const auto millis =
      std::chrono::duration_cast<std::chrono::milliseconds>(entry.timestamp.time_since_epoch())
        .count()
      % 1000;
    char timestamp[40];
    std::snprintf(
      timestamp,
      sizeof(timestamp),
      "%02d:%02d:%02d.%03d",
      local.tm_hour,
      local.tm_min,
      local.tm_sec,
      static_cast<int>(millis)
    );

    std::string line;
    line.reserve(48 + entry.tag.size() + entry.message.size());
    line += timestamp;
    line += " [";
    line += level_name(entry.level);
    line += "] [";
    line += entry.tag;
    line += "] ";
    line += entry.message;
    return line;
  }

  struct LogPanelState {
    LogLevel minimum = LogLevel::Trace;
  };
#endif

} // namespace

void configure(const LogConfig& config) {
  state().configure(config);
}

bool should_log(LogLevel level, std::string_view tag) {
  return state().should_log(level, tag);
}

void write(LogLevel level, std::string_view tag, std::string_view message) {
  state().write(level, tag, message);
}

std::string_view level_name(LogLevel level) {
  switch (level) {
    case LogLevel::Trace:
      return "trace";
    case LogLevel::Debug:
      return "debug";
    case LogLevel::Info:
      return "info";
    case LogLevel::Warn:
      return "warn";
    case LogLevel::Error:
      return "error";
    case LogLevel::Off:
      return "off";
  }
  return "info";
}

std::vector<LogEntry> recent_entries() {
  return state().recent_entries();
}

void clear_history() {
  state().clear_history();
}

} // namespace hierro::log

namespace hierro {

hierro::Status LogPlugin::build(App& app) {
  log::configure(this->config_);

#if HIERRO_ENABLE_DEBUG_TOOLS
  app.add_system(Stage::Startup, [](World& world) {
    auto panel = std::make_shared<log::LogPanelState>();
    register_debug_panel_if_present(world, "Log", 5, false, [panel](World&, DebugUi& ui) {
      const std::array<std::string_view, 6> levels {
        "Trace", "Debug", "Info", "Warn", "Error", "Off",
      };
      int selected = static_cast<int>(panel->minimum);
      if (ui.combo("Level", selected, levels)) {
        panel->minimum = static_cast<LogLevel>(std::clamp(selected, 0, 5));
      }
      if (ui.button("Clear")) {
        log::clear_history();
      }

      const auto entries = log::recent_entries();
      size_t visible = 0;
      for (const auto& entry : entries) {
        if (entry.level >= panel->minimum) {
          ++visible;
        }
      }
      ui.text(
        "Showing " + std::to_string(visible) + " / " + std::to_string(entries.size()) + " entries"
      );

      constexpr size_t kMaxVisible = 200;
      size_t skip = visible > kMaxVisible ? visible - kMaxVisible : 0;
      for (const auto& entry : entries) {
        if (entry.level < panel->minimum) {
          continue;
        }
        if (skip > 0) {
          --skip;
          continue;
        }
        ui.text(log::format_entry(entry));
      }
    });
  });
#else
  (void)app;
#endif

  return hierro::Ok();
}

} // namespace hierro
