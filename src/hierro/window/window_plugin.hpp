#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/window/window.hpp"
#include <string_view>

namespace hierro {

class WindowPlugin final: public Plugin {
public:
  explicit WindowPlugin(WindowConfig config = {});

  std::string_view name() const override;
  std::vector<PluginId> before_plugins() const override;
  hierro::Status build(App& app) override;

private:
  WindowConfig config_;
  Extent2D last_extent_ {};
};

} // namespace hierro
