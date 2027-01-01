#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/scene2d/components_2d.hpp"
#include <entt/entity/entity.hpp>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace hierro {

class World;

// Box2D works in meters. Scene2d positions and collider dimensions are pixels;
// the plugin converts both directions using this factor.
struct Physics2dConfig {
  glm::vec2 gravity { 0.f, -980.f };
  float pixels_per_meter = 32.f;
  int substep_count = 4;
};

enum class BodyType2d : uint8_t {
  Static = 0,
  Dynamic = 1,
  Kinematic = 2,
};

struct RigidBody2d {
  BodyType2d type = BodyType2d::Dynamic;
  bool fixed_rotation = false;
  float linear_damping = 0.f;
  float angular_damping = 0.f;
  float gravity_scale = 1.f;
  bool is_bullet = false;
};

enum class ColliderShape2dKind : uint8_t {
  Box = 0,
  Circle = 1,
  Capsule = 2,
};

struct ColliderShape2d {
  ColliderShape2dKind kind = ColliderShape2dKind::Box;
  glm::vec2 half_extents { 0.5f };
  float radius = 0.5f;
  glm::vec2 p1 { 0.f, -0.5f };
  glm::vec2 p2 { 0.f, 0.5f };

  static ColliderShape2d box(glm::vec2 half_extents) {
    ColliderShape2d shape;
    shape.kind = ColliderShape2dKind::Box;
    shape.half_extents = half_extents;
    return shape;
  }

  static ColliderShape2d circle(float radius) {
    ColliderShape2d shape;
    shape.kind = ColliderShape2dKind::Circle;
    shape.radius = radius;
    return shape;
  }

  static ColliderShape2d capsule(glm::vec2 p1, glm::vec2 p2, float radius) {
    ColliderShape2d shape;
    shape.kind = ColliderShape2dKind::Capsule;
    shape.p1 = p1;
    shape.p2 = p2;
    shape.radius = radius;
    return shape;
  }
};

struct Collider2d {
  ColliderShape2d shape;
  glm::vec2 offset { 0.f };
  float density = 1.f;
  float friction = 0.3f;
  float restitution = 0.f;
  bool is_sensor = false;
  uint64_t category_bits = 1;
  uint64_t mask_bits = ~0ULL;

  // Dimensions are full width/height in pixels; Box2D receives half extents.
  static Collider2d box(float width, float height) {
    Collider2d collider;
    collider.shape = ColliderShape2d::box({ width * 0.5f, height * 0.5f });
    return collider;
  }

  static Collider2d circle(float radius) {
    Collider2d collider;
    collider.shape = ColliderShape2d::circle(radius);
    return collider;
  }

  // Height is the full capsule length, radius is the cap radius, both pixels.
  static Collider2d capsule(float height, float radius) {
    Collider2d collider;
    collider.shape =
      ColliderShape2d::capsule({ 0.f, -height * 0.5f }, { 0.f, height * 0.5f }, radius);
    return collider;
  }
};

struct Velocity2d {
  glm::vec2 linear { 0.f };
  float angular = 0.f;
};

struct CollisionEvent2d {
  entt::entity a = entt::null;
  entt::entity b = entt::null;
  glm::vec2 point { 0.f };
  glm::vec2 normal { 0.f };
  bool started = true;
};

struct RaycastHit2d {
  entt::entity entity = entt::null;
  glm::vec2 point { 0.f };
  glm::vec2 normal { 0.f };
  float fraction = 0.f;
};

class Physics2dWorld {
public:
  explicit Physics2dWorld(const Physics2dConfig& config = {});
  ~Physics2dWorld();

  Physics2dWorld(const Physics2dWorld&) = delete;
  Physics2dWorld& operator=(const Physics2dWorld&) = delete;
  Physics2dWorld(Physics2dWorld&&) noexcept;
  Physics2dWorld& operator=(Physics2dWorld&&) noexcept;

  void apply_impulse(entt::entity entity, glm::vec2 impulse);
  void apply_force(entt::entity entity, glm::vec2 force);
  void set_position(entt::entity entity, glm::vec2 position);
  std::optional<RaycastHit2d>
  raycast(glm::vec2 origin, glm::vec2 translation, uint64_t mask = ~0ULL);

  void set_gravity(glm::vec2 gravity);
  glm::vec2 gravity() const;
  uint32_t body_count() const;

  struct Impl;

private:
  void create_body(
    entt::entity entity,
    const Transform& transform,
    const RigidBody2d& rigid_body,
    const Collider2d& collider
  );
  void destroy_body(entt::entity entity);
  void step(World& world, float delta_seconds, int substep_count);
  void sync_bodies(World& world);
  void dispatch_events(World& world);

  std::unique_ptr<Impl> impl_;

  friend class Physics2dPlugin;
};

class Physics2dPlugin final: public Plugin {
public:
  explicit Physics2dPlugin(Physics2dConfig config = {});
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  Physics2dConfig config_;
};

} // namespace hierro
