#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <string_view>

namespace hierro {

class World;

struct Ray {
  glm::vec3 origin { 0.f };
  glm::vec3 direction { 0.f, 0.f, -1.f };
};

struct Pickable {
  bool enabled = true;
};

struct PickingHit {
  entt::entity entity = entt::null;
  glm::vec3 point { 0.f };
  glm::vec3 normal { 0.f };
  float distance = 0.f;
};

struct PickingState {
  bool enabled = true;
  std::optional<PickingHit> hovered;
  std::optional<PickingHit> selected;
  std::optional<PickingHit> pressed;
};

struct EntityPickedEvent {
  PickingHit hit;
};

Ray screen_point_to_ray(
  const FrameCamera& camera,
  glm::vec2 screen_pos_logical,
  Extent2D viewport_logical
);
std::optional<PickingHit>
raycast_scene(World& world, const Ray& ray, RenderLayers layers = RenderLayers::all());

void apply_picking_frame(
  World& world,
  const std::optional<PickingHit>& hovered_hit,
  glm::vec2 screen_position,
  bool left_just_pressed,
  bool left_just_released
);

class PickingPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
