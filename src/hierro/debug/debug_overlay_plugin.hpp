#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/debug/debug_ui_tree.hpp"
#include <string>
#include <string_view>
#include <unordered_map>

namespace hierro {

class DebugOverlayPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  bool preview_enabled_ = false;
  bool show_inactive_passes_ = false;
  std::string selected_image_;
  std::unordered_map<std::string, float> timing_ema_;
  DebugUiTree ui_tree_;
};

} // namespace hierro
