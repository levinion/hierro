#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <glm/glm.hpp>
#include <string_view>

namespace hierro {

struct FreeCamera {
  bool enabled = true;
  float move_speed = 4.f;
  float boost_multiplier = 2.5f;
  float look_sensitivity = 0.0025f;
  float min_speed = 0.5f;
  float max_speed = 64.f;
  float scroll_speed_factor = 1.15f;
  float damping = 12.f;
  bool toggle_cursor_lock_with_m = true;
  glm::vec3 world_up { 0.f, 1.f, 0.f };
  float yaw = 0.f;
  float pitch = 0.f;
  bool initialized = false;
  glm::vec3 velocity { 0.f };
  bool cursor_locked = false;
  bool cursor_lock_toggled = false;
};

class FreeCameraPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  bool cursor_locked_ = false;
};

} // namespace hierro
