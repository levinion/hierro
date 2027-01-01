#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace hierro {

struct ShaderHotReloadConfig {
  float poll_interval_seconds = 0.25f;
  bool enable_hotkey_f5 = true;
};

struct ShaderHotReloadStatus {
  uint32_t total_reloads = 0;
  uint32_t last_reloaded_count = 0;
  uint32_t last_failed_count = 0;
  std::string last_error;
  bool request_reload = false;
};

class ShaderHotReloadPlugin final: public Plugin {
public:
  explicit ShaderHotReloadPlugin(ShaderHotReloadConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  ShaderHotReloadConfig config_;
  std::chrono::steady_clock::time_point last_poll_ {};
};

} // namespace hierro
