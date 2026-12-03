#pragma once

#include "hierro/core/plugin.hpp"
#include <glm/glm.hpp>
#include <string_view>

namespace hierro {

struct FlyCamera {
  float move_speed = 4.f;
  float boost_multiplier = 2.5f;
  float look_sensitivity = 0.0025f;
  glm::vec3 world_up { 0.f, 1.f, 0.f };
  float yaw = 0.f;
  float pitch = 0.f;
  bool initialized = false;
};

class FlyCameraPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  bool cursor_locked_ = false;
};

} // namespace hierro
