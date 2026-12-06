#include "hierro/core/app.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/time.hpp"
#include "hierro/physics2d.hpp"
#include <cmath>
#include <cstdint>

#include "check.hpp"

namespace {

hierro::Status run_physics2d() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::Physics2dPlugin>(hierro::Physics2dConfig {
    .gravity = { 0.f, -980.f },
    .pixels_per_meter = 32.f,
    .substep_count = 4,
  });

  const auto floor = app.world().spawn(
    hierro::Transform2d { .position = { 0.f, -50.f } },
    hierro::RigidBody2d { .type = hierro::BodyType2d::Static },
    hierro::Collider2d::box(400.f, 20.f)
  );
  const auto falling = app.world().spawn(
    hierro::Transform2d { .position = { 0.f, 100.f } },
    hierro::RigidBody2d { .type = hierro::BodyType2d::Dynamic },
    hierro::Collider2d::circle(10.f),
    hierro::Velocity2d {}
  );
  const auto wall = app.world().spawn(
    hierro::Transform2d { .position = { 100.f, 0.f } },
    hierro::RigidBody2d { .type = hierro::BodyType2d::Static },
    hierro::Collider2d::box(20.f, 200.f)
  );

  bool started_contact = false;
  for (uint32_t frame = 0; frame < 180; ++frame) {
    RETURN_IF_ERROR(app.update());
    const auto& events = app.world().resource<hierro::Events<hierro::CollisionEvent2d>>();
    for (const auto& event : events.current()) {
      if (
        event.started
        && ((event.a == falling && event.b == floor) || (event.a == floor && event.b == falling))
      ) {
        started_contact = true;
      }
    }
  }

  auto& world = app.world();
  auto& physics = world.resource<hierro::Physics2dWorld>();
  auto& registry = world.registry();
  const auto& falling_transform = registry.get<hierro::Transform2d>(falling);
  test::check(
    physics.body_count() == 3 && falling_transform.position.y < 100.f
      && falling_transform.position.y > -80.f,
    "dynamic body falls onto the static floor"
  );

  test::check(started_contact, "falling body emits CollisionEvent2d on contact");

  const auto ray = physics.raycast({ 0.f, 0.f }, { 200.f, 0.f });
  test::check(
    ray && ray->entity == wall && ray->normal.x < 0.f && ray->fraction > 0.f && ray->fraction < 1.f,
    "physics raycast hits the static wall with the expected entity and normal"
  );

  const float before_impulse = registry.get<hierro::Transform2d>(falling).position.x;
  physics.apply_impulse(falling, { 2000.f, 0.f });
  RETURN_IF_ERROR(app.update());
  test::check(
    registry.get<hierro::Transform2d>(falling).position.x > before_impulse + 0.01f,
    "apply_impulse moves a dynamic body"
  );

  world.despawn(falling);
  RETURN_IF_ERROR(app.update());
  test::check(
    physics.body_count() == 2,
    "despawning an entity removes its Box2D body without leaking"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_physics2d());
  return test::report();
}
