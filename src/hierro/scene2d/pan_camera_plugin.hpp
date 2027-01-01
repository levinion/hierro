#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <string_view>

namespace hierro {

struct PanCamera {
  float pan_speed = 400.f;
  float zoom_sensitivity = 0.12f;
  float min_zoom = 0.1f;
  float max_zoom = 10.f;
  bool drag_pan = true;
  bool enabled = true;
};

class PanCameraPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
