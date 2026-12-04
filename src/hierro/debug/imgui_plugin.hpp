#pragma once

#include "hierro/core/plugin.hpp"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hierro {

class World;

struct DebugPanel {
  std::string title;
  std::function<void(World&)> draw;
};

struct DebugUiRegistry {
  std::vector<DebugPanel> panels;

  void add_panel(std::string title, std::function<void(World&)> draw_fn) {
    panels.push_back(DebugPanel { std::move(title), std::move(draw_fn) });
  }
};

class ImGuiPlugin final: public Plugin {
public:
  ImGuiPlugin();
  ~ImGuiPlugin() override;

  ImGuiPlugin(const ImGuiPlugin&) = delete;
  ImGuiPlugin& operator=(const ImGuiPlugin&) = delete;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
