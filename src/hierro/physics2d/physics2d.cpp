#include "hierro/physics2d/physics2d.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/ecs/world.hpp"
#include <box2d/box2d.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>

namespace hierro {
namespace {
  b2BodyType to_b2_body_type(BodyType2d type) {
    switch (type) {
      case BodyType2d::Static:
        return b2_staticBody;
      case BodyType2d::Kinematic:
        return b2_kinematicBody;
      case BodyType2d::Dynamic:
        return b2_dynamicBody;
    }
    return b2_dynamicBody;
  }

  b2Vec2 to_b2(glm::vec2 value, float pixels_per_meter) {
    return { value.x / pixels_per_meter, value.y / pixels_per_meter };
  }

  glm::vec2 from_b2(b2Vec2 value, float pixels_per_meter) {
    return { value.x * pixels_per_meter, value.y * pixels_per_meter };
  }

  void* entity_user_data(entt::entity entity) {
    // Offset by one so the first Entt entity (index 0) is not encoded as a
    // null pointer, which Box2D reserves for "no user data".
    return reinterpret_cast<void*>(static_cast<uintptr_t>(entt::to_integral(entity)) + 1u);
  }

  entt::entity entity_from_user_data(void* data) {
    if (!data) {
      return entt::null;
    }
    return static_cast<entt::entity>(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data) - 1u));
  }
} // namespace

struct Physics2dWorld::Impl {
  b2WorldId world {};
  std::unordered_map<entt::entity, b2BodyId> bodies;
  float pixels_per_meter = 32.f;
  glm::vec2 gravity { 0.f, -980.f };

  explicit Impl(const Physics2dConfig& config) :
    pixels_per_meter(std::max(config.pixels_per_meter, 0.0001f)),
    gravity(config.gravity) {
    b2WorldDef definition = b2DefaultWorldDef();
    definition.gravity = to_b2(config.gravity, this->pixels_per_meter);
    this->world = b2CreateWorld(&definition);
  }

  ~Impl() {
    if (b2World_IsValid(this->world)) {
      b2DestroyWorld(this->world);
    }
  }

  b2BodyId find(entt::entity entity) const {
    const auto found = this->bodies.find(entity);
    return found == this->bodies.end() ? b2_nullBodyId : found->second;
  }
};

Physics2dWorld::Physics2dWorld(const Physics2dConfig& config) :
  impl_(std::make_unique<Impl>(config)) {}

Physics2dWorld::~Physics2dWorld() = default;

Physics2dWorld::Physics2dWorld(Physics2dWorld&&) noexcept = default;

Physics2dWorld& Physics2dWorld::operator=(Physics2dWorld&&) noexcept = default;

void Physics2dWorld::set_gravity(glm::vec2 gravity) {
  if (!this->impl_) {
    return;
  }
  this->impl_->gravity = gravity;
  if (b2World_IsValid(this->impl_->world)) {
    b2World_SetGravity(this->impl_->world, to_b2(gravity, this->impl_->pixels_per_meter));
  }
}

glm::vec2 Physics2dWorld::gravity() const {
  return this->impl_ ? this->impl_->gravity : glm::vec2 { 0.f, -980.f };
}

uint32_t Physics2dWorld::body_count() const {
  return this->impl_ ? static_cast<uint32_t>(this->impl_->bodies.size()) : 0u;
}

void Physics2dWorld::create_body(
  entt::entity entity,
  const Transform& transform,
  const RigidBody2d& rigid_body,
  const Collider2d& collider
) {
  if (
    !this->impl_ || !b2World_IsValid(this->impl_->world)
    || b2Body_IsValid(this->impl_->find(entity))
  ) {
    return;
  }
  const float ppm = this->impl_->pixels_per_meter;
  b2BodyDef body_definition = b2DefaultBodyDef();
  body_definition.type = to_b2_body_type(rigid_body.type);
  body_definition.position = to_b2(transform.xy(), ppm);
  body_definition.rotation = b2MakeRot(transform.rotation_z());
  body_definition.fixedRotation = rigid_body.fixed_rotation;
  body_definition.linearDamping = std::max(rigid_body.linear_damping, 0.f);
  body_definition.angularDamping = std::max(rigid_body.angular_damping, 0.f);
  body_definition.gravityScale = rigid_body.gravity_scale;
  body_definition.isBullet = rigid_body.is_bullet;
  const b2BodyId body = b2CreateBody(this->impl_->world, &body_definition);
  if (!b2Body_IsValid(body)) {
    return;
  }

  b2ShapeDef shape_definition = b2DefaultShapeDef();
  shape_definition.density = std::max(collider.density, 0.f);
  shape_definition.material.friction = std::max(collider.friction, 0.f);
  shape_definition.material.restitution = std::max(collider.restitution, 0.f);
  shape_definition.isSensor = collider.is_sensor;
  shape_definition.enableContactEvents = !collider.is_sensor;
  shape_definition.enableSensorEvents = collider.is_sensor;
  shape_definition.filter.categoryBits = collider.category_bits;
  shape_definition.filter.maskBits = collider.mask_bits;
  shape_definition.userData = entity_user_data(entity);

  const glm::vec2 scale = glm::abs(glm::vec2(transform.scale));
  const glm::vec2 offset = collider.offset * scale;
  const auto& shape = collider.shape;
  switch (shape.kind) {
    case ColliderShape2dKind::Box: {
      const b2Polygon polygon = b2MakeOffsetBox(
        std::max(shape.half_extents.x * scale.x, 0.0001f) / ppm,
        std::max(shape.half_extents.y * scale.y, 0.0001f) / ppm,
        to_b2(offset, ppm),
        b2MakeRot(0.f)
      );
      (void)b2CreatePolygonShape(body, &shape_definition, &polygon);
      break;
    }
    case ColliderShape2dKind::Circle: {
      const b2Circle circle {
        to_b2(offset, ppm),
        std::max(shape.radius * std::max(scale.x, scale.y), 0.0001f) / ppm,
      };
      (void)b2CreateCircleShape(body, &shape_definition, &circle);
      break;
    }
    case ColliderShape2dKind::Capsule: {
      const b2Capsule capsule {
        to_b2(shape.p1 * scale + offset, ppm),
        to_b2(shape.p2 * scale + offset, ppm),
        std::max(shape.radius * std::max(scale.x, scale.y), 0.0001f) / ppm,
      };
      (void)b2CreateCapsuleShape(body, &shape_definition, &capsule);
      break;
    }
  }
  this->impl_->bodies.emplace(entity, body);
}

void Physics2dWorld::destroy_body(entt::entity entity) {
  if (!this->impl_) {
    return;
  }
  const auto found = this->impl_->bodies.find(entity);
  if (found == this->impl_->bodies.end()) {
    return;
  }
  if (b2Body_IsValid(found->second)) {
    b2DestroyBody(found->second);
  }
  this->impl_->bodies.erase(found);
}

void Physics2dWorld::sync_bodies(World& world) {
  auto& registry = world.registry();
  const float ppm = this->impl_->pixels_per_meter;
  for (auto& [entity, body] : this->impl_->bodies) {
    if (!registry.valid(entity) || !registry.all_of<Transform>(entity)) {
      continue;
    }
    const b2Vec2 position = b2Body_GetPosition(body);
    const b2Rot rotation = b2Body_GetRotation(body);
    auto& transform = registry.get<Transform>(entity);
    const glm::vec2 xy = from_b2(position, ppm);
    transform.position.x = xy.x;
    transform.position.y = xy.y;
    transform.rotation = glm::angleAxis(b2Rot_GetAngle(rotation), glm::vec3(0.f, 0.f, 1.f));
    world.mark_changed<Transform>(entity);

    if (auto* velocity = registry.try_get<Velocity2d>(entity); velocity) {
      velocity->linear = from_b2(b2Body_GetLinearVelocity(body), ppm);
      velocity->angular = b2Body_GetAngularVelocity(body);
    }
  }
}

void Physics2dWorld::dispatch_events(World& world) {
  auto* events = world.try_resource<Events<CollisionEvent2d>>();
  if (!events || !this->impl_ || !b2World_IsValid(this->impl_->world)) {
    return;
  }
  const float ppm = this->impl_->pixels_per_meter;
  const b2ContactEvents contacts = b2World_GetContactEvents(this->impl_->world);
  for (int i = 0; i < contacts.beginCount; ++i) {
    const auto& contact = contacts.beginEvents[i];
    const entt::entity a = entity_from_user_data(b2Shape_GetUserData(contact.shapeIdA));
    const entt::entity b = entity_from_user_data(b2Shape_GetUserData(contact.shapeIdB));
    if (a == entt::null || b == entt::null) {
      continue;
    }
    const b2Vec2 point = contact.manifold.pointCount > 0
      ? contact.manifold.points[0].point
      : b2Body_GetPosition(b2Shape_GetBody(contact.shapeIdA));
    events->send(
      CollisionEvent2d {
        .a = a,
        .b = b,
        .point = from_b2(point, ppm),
        .normal = { contact.manifold.normal.x, contact.manifold.normal.y },
        .started = true,
      }
    );
  }
  for (int i = 0; i < contacts.endCount; ++i) {
    const auto& contact = contacts.endEvents[i];
    if (!b2Shape_IsValid(contact.shapeIdA) || !b2Shape_IsValid(contact.shapeIdB)) {
      continue;
    }
    const entt::entity a = entity_from_user_data(b2Shape_GetUserData(contact.shapeIdA));
    const entt::entity b = entity_from_user_data(b2Shape_GetUserData(contact.shapeIdB));
    if (a == entt::null || b == entt::null) {
      continue;
    }
    events->send(
      CollisionEvent2d {
        .a = a,
        .b = b,
        .started = false,
      }
    );
  }
}

void Physics2dWorld::step(World& world, float delta_seconds, int substep_count) {
  if (!this->impl_ || !b2World_IsValid(this->impl_->world)) {
    return;
  }
  auto& registry = world.registry();

  for (auto it = this->impl_->bodies.begin(); it != this->impl_->bodies.end();) {
    const auto entity = it->first;
    if (!registry.valid(entity) || !registry.all_of<Transform, RigidBody2d, Collider2d>(entity)) {
      if (b2Body_IsValid(it->second)) {
        b2DestroyBody(it->second);
      }
      it = this->impl_->bodies.erase(it);
    } else {
      ++it;
    }
  }

  for (auto [entity, transform, rigid_body, collider] :
       registry.view<Transform, RigidBody2d, Collider2d>().each()) {
    if (this->impl_->bodies.contains(entity)) {
      continue;
    }
    this->create_body(entity, transform, rigid_body, collider);
    const b2BodyId body = this->impl_->find(entity);
    if (b2Body_IsValid(body)) {
      if (const auto* velocity = registry.try_get<Velocity2d>(entity); velocity) {
        b2Body_SetLinearVelocity(body, to_b2(velocity->linear, this->impl_->pixels_per_meter));
        b2Body_SetAngularVelocity(body, velocity->angular);
      }
    }
  }

  const float ppm = this->impl_->pixels_per_meter;
  for (auto& [entity, body] : this->impl_->bodies) {
    if (!registry.valid(entity) || !registry.all_of<Transform, RigidBody2d>(entity)) {
      continue;
    }
    const auto& rigid_body = registry.get<RigidBody2d>(entity);
    if (rigid_body.type != BodyType2d::Dynamic) {
      const auto& transform = registry.get<Transform>(entity);
      b2Body_SetTransform(body, to_b2(transform.xy(), ppm), b2MakeRot(transform.rotation_z()));
      if (const auto* velocity = registry.try_get<Velocity2d>(entity); velocity) {
        b2Body_SetLinearVelocity(body, to_b2(velocity->linear, ppm));
        b2Body_SetAngularVelocity(body, velocity->angular);
      }
    }
  }

  b2World_Step(this->impl_->world, std::max(delta_seconds, 0.0001f), std::max(substep_count, 1));
  this->sync_bodies(world);
  this->dispatch_events(world);
}

void Physics2dWorld::apply_impulse(entt::entity entity, glm::vec2 impulse) {
  if (!this->impl_) {
    return;
  }
  const b2BodyId body = this->impl_->find(entity);
  if (b2Body_IsValid(body)) {
    b2Body_ApplyLinearImpulseToCenter(body, to_b2(impulse, this->impl_->pixels_per_meter), true);
  }
}

void Physics2dWorld::apply_force(entt::entity entity, glm::vec2 force) {
  if (!this->impl_) {
    return;
  }
  const b2BodyId body = this->impl_->find(entity);
  if (b2Body_IsValid(body)) {
    b2Body_ApplyForceToCenter(body, to_b2(force, this->impl_->pixels_per_meter), true);
  }
}

void Physics2dWorld::set_position(entt::entity entity, glm::vec2 position) {
  if (!this->impl_) {
    return;
  }
  const b2BodyId body = this->impl_->find(entity);
  if (b2Body_IsValid(body)) {
    b2Body_SetTransform(
      body,
      to_b2(position, this->impl_->pixels_per_meter),
      b2Body_GetRotation(body)
    );
  }
}

std::optional<RaycastHit2d>
Physics2dWorld::raycast(glm::vec2 origin, glm::vec2 translation, uint64_t mask) {
  if (!this->impl_ || !b2World_IsValid(this->impl_->world)) {
    return std::nullopt;
  }
  b2QueryFilter filter = b2DefaultQueryFilter();
  filter.maskBits = mask;
  const b2RayResult result = b2World_CastRayClosest(
    this->impl_->world,
    to_b2(origin, this->impl_->pixels_per_meter),
    to_b2(translation, this->impl_->pixels_per_meter),
    filter
  );
  if (!result.hit || !b2Shape_IsValid(result.shapeId)) {
    return std::nullopt;
  }
  const entt::entity entity = entity_from_user_data(b2Shape_GetUserData(result.shapeId));
  if (entity == entt::null) {
    return std::nullopt;
  }
  return RaycastHit2d {
    .entity = entity,
    .point = from_b2(result.point, this->impl_->pixels_per_meter),
    .normal = { result.normal.x, result.normal.y },
    .fraction = result.fraction,
  };
}

Physics2dPlugin::Physics2dPlugin(Physics2dConfig config) : config_(config) {}

std::string_view Physics2dPlugin::name() const {
  return "physics2d";
}

std::vector<PluginId> Physics2dPlugin::requires_plugins() const {
  return { plugin_id<TimePlugin>() };
}

hierro::Status Physics2dPlugin::build(App& app) {
  auto& world = app.world();
  world.register_required<RigidBody2d, Transform>();
  world.register_required<Collider2d, Transform>();
  auto& config = world.ensure_resource<Physics2dConfig>(this->config_);
  world.ensure_resource<Physics2dWorld>(config);
  world.ensure_resource<Events<CollisionEvent2d>>();

  app.add_system(Stage::FixedUpdate, [](World& world) {
    auto* config = world.try_resource<Physics2dConfig>();
    auto* physics = world.try_resource<Physics2dWorld>();
    auto* time = world.try_resource<Time>();
    if (!config || !physics || !time) {
      return;
    }
    physics->step(world, time->delta_seconds, config->substep_count);
  });

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Physics 2D", 230, false, [](World& world, DebugUi& ui) {
      auto* config = world.try_resource<Physics2dConfig>();
      auto* physics = world.try_resource<Physics2dWorld>();
      if (!config || !physics) {
        return;
      }
      ui.text("Bodies: " + std::to_string(physics->body_count()));
      bool changed = false;
      changed = ui.drag_float("Gravity X", config->gravity.x, 10.f, -5000.f, 5000.f) || changed;
      changed = ui.drag_float("Gravity Y", config->gravity.y, 10.f, -5000.f, 5000.f) || changed;
      if (changed) {
        physics->set_gravity(config->gravity);
      }
    });
  });
  return hierro::Ok();
}

} // namespace hierro
