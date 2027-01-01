#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <glm/glm.hpp>
#include <string_view>

namespace hierro {

struct OrbitCamera {
  glm::vec3 focus { 0.f };
  float distance = 6.f;
  float min_distance = 0.25f;
  float max_distance = 200.f;
  float yaw = 0.f;
  float pitch = 0.35f;
  float min_pitch = -1.52f;
  float max_pitch = 1.52f;
  float rotate_sensitivity = 0.005f;
  float pan_sensitivity = 0.002f;
  float zoom_sensitivity = 0.12f;
  float damping = 12.f;
  bool enabled = true;
  bool initialized = false;
  bool left_drag_orbit = false;
};

class OrbitCameraPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
