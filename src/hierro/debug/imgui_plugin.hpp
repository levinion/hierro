#pragma once

#include "hierro/core/plugin.hpp"
#include <memory>
#include <string_view>

namespace hierro {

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
