#include "scene_test_support.hpp"
#include "hierro/scene/effects/effects_3d.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include <cmath>
#include <vector>

namespace {

bool finite_vec3(glm::vec3 value) {
  return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

hierro::Status run_material_tint_extract() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  hierro::World world;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(auto mesh, make_mesh_asset(world, resources, "tint_triangle", make_triangle()));
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial base;
  base.base_color = { 0.2f, 0.4f, 0.6f, 1.f };
  base.emissive = { 0.1f, 0.2f, 0.3f };
  const auto material = materials.add(base);

  const auto camera_transform = hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f });
  world.spawn(
    camera_transform,
    hierro::GlobalTransform { camera_transform.matrix() },
    hierro::Camera {}
  );

  const auto plain = world.spawn(
    hierro::Transform {},
    hierro::GlobalTransform {},
    hierro::MeshRenderer { mesh, material, true }
  );
  const auto tinted = world.spawn(
    hierro::Transform {},
    hierro::GlobalTransform {},
    hierro::MeshRenderer { mesh, material, true },
    hierro::MaterialTint {
      .color_tint = { 0.5f, 0.25f, 2.f, 0.75f },
      .emissive_add = { 1.5f, 0.5f, 0.1f, 0.6f },
    }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(world.registry(), resources, 1.f));
  const auto& draws = world.resource<hierro::FrameDraws>();
  const hierro::DrawItem* plain_draw = nullptr;
  const hierro::DrawItem* tinted_draw = nullptr;
  for (const auto& draw : draws.items) {
    if (draw.entity_id == static_cast<uint32_t>(entt::to_integral(plain))) {
      plain_draw = &draw;
    } else if (draw.entity_id == static_cast<uint32_t>(entt::to_integral(tinted))) {
      tinted_draw = &draw;
    }
  }
  test::check(plain_draw && tinted_draw, "extract_scene emits both MaterialTint test draws");
  if (plain_draw) {
    test::check(
      plain_draw->color_tint == glm::vec4(1.f) && plain_draw->emissive_add == glm::vec4(0.f),
      "entities without MaterialTint extract identity tint defaults"
    );
  }
  if (tinted_draw) {
    test::check(
      tinted_draw->color_tint == glm::vec4(0.5f, 0.25f, 2.f, 0.75f)
        && tinted_draw->emissive_add == glm::vec4(1.5f, 0.5f, 0.1f, 0.6f),
      "MaterialTint overrides extract into DrawItem"
    );
  }
  return hierro::Ok();
}

hierro::Status run_particle_queue() {
  hierro::Particle3dQueue queue;
  hierro::Particle3d particle;
  particle.position = { 0.f, 0.f, 0.f };
  particle.velocity = { 2.f, 0.f, 0.f };
  particle.lifetime = 1.f;
  particle.gravity = { 0.f, -10.f, 0.f };
  queue.emit(particle);
  test::check(queue.active_count() == 1, "Particle3dQueue::emit appends a live particle");

  queue.update(0.25f);
  test::check(
    queue.particles.size() == 1 && std::abs(queue.particles[0].age - 0.25f) < 0.0001f
      && std::abs(queue.particles[0].position.x - 0.5f) < 0.0001f
      && std::abs(queue.particles[0].velocity.y + 2.5f) < 0.0001f,
    "Particle3dQueue advances age, velocity and position"
  );
  queue.update(0.8f);
  test::check(queue.particles.empty(), "Particle3dQueue automatically reclaims expired particles");

  hierro::Particle3dBurstDesc burst;
  burst.count = 12;
  burst.position = { 1.f, 2.f, 3.f };
  burst.direction = { 0.f, 1.f, 0.f };
  burst.speed_min = 3.f;
  burst.speed_max = 3.f;
  burst.lifetime_min = 2.f;
  burst.lifetime_max = 2.f;
  burst.gravity = { 0.f, 0.f, 0.f };
  queue.burst(burst);
  bool all_positioned = queue.particles.size() == 12;
  bool all_moving = true;
  for (const auto& value : queue.particles) {
    all_positioned = all_positioned && value.position == glm::vec3(1.f, 2.f, 3.f);
    all_moving = all_moving && std::abs(glm::length(value.velocity) - 3.f) < 0.0001f;
  }
  test::check(all_positioned && all_moving, "Particle3dQueue::burst expands a radial burst");

  queue.burst(glm::vec3(9.f, 8.f, 7.f), 3, burst);
  test::check(
    queue.particles.size() == 15 && queue.particles.back().position == glm::vec3(9.f, 8.f, 7.f),
    "Particle3dQueue::burst position overload works"
  );

  hierro::Particle3d dead;
  dead.lifetime = 0.f;
  queue.emit(dead);
  test::check(queue.active_count() == 15, "Particle3dQueue rejects non-positive lifetimes");

  hierro::Particle3dEmitter emitter;
  emitter.burst(5);
  test::check(emitter.pending_burst == 5, "Particle3dEmitter::burst queues a burst");
  return hierro::Ok();
}

hierro::Status run_ribbon_queue() {
  std::vector<hierro::Ribbon3dPoint> points {
    { { -1.f, 0.f, 0.f }, 0.2f, { 1.f, 0.5f, 0.25f, 1.f } },
    { { 0.f, 0.5f, 0.f }, 0.3f, { 1.f, 0.7f, 0.35f, 0.9f } },
    { { 1.f, 0.f, 0.f }, 0.15f, { 1.f, 1.f, 0.5f, 0.5f } },
    { { 2.f, -0.5f, 0.f }, 0.05f, { 1.f, 1.f, 1.f, 0.f } },
  };
  std::vector<hierro::Ribbon3dVertex> vertices;
  hierro::Ribbon3dQueue::build_vertices(points, { 0.f, 0.f, 4.f }, vertices);
  test::check(
    vertices.size() == (points.size() - 1) * 6,
    "Ribbon3dQueue expands a four-point band into six vertices per segment"
  );
  bool finite = true;
  for (const auto& vertex : vertices) {
    finite = finite && finite_vec3(vertex.position) && std::isfinite(vertex.color.a)
      && std::isfinite(vertex.uv.x) && std::isfinite(vertex.uv.y);
  }
  test::check(finite, "Ribbon3dQueue vertex positions and attributes are finite");

  std::vector<hierro::Ribbon3dPoint> single { points.front() };
  vertices.clear();
  hierro::Ribbon3dQueue::build_vertices(single, { 0.f, 0.f, 4.f }, vertices);
  test::check(vertices.empty(), "Ribbon3dQueue rejects fewer than two points safely");

  std::vector<hierro::Ribbon3dPoint> degenerate(3, points.front());
  hierro::Ribbon3dQueue::build_vertices(degenerate, { 0.f, 0.f, 4.f }, vertices);
  test::check(
    vertices.size() == 12 && finite_vec3(vertices.front().position),
    "Ribbon3dQueue handles degenerate control points without NaNs"
  );

  hierro::Ribbon3dQueue queue;
  queue.push_ribbon(points, true);
  test::check(queue.ribbons.size() == 1, "Ribbon3dQueue::push_ribbon stores a transient band");
  vertices.clear();
  queue.build_all({ 0.f, 0.f, 4.f }, true, vertices);
  test::check(vertices.size() == 18, "Ribbon3dQueue::build_all emits additive geometry");
  queue.clear_transient();
  test::check(queue.ribbons.empty(), "Ribbon3dQueue clears one-frame transient ribbons");

  const auto lifetime_id = queue.push_ribbon(points, 0.5f, false);
  test::check(lifetime_id != 0 && queue.ribbons.size() == 1, "persistent ribbons receive an id");
  queue.update(0.25f);
  test::check(queue.ribbons.size() == 1, "persistent ribbons survive before their lifetime");
  queue.update(0.3f);
  test::check(queue.ribbons.empty(), "persistent ribbons expire automatically");
  return hierro::Ok();
}

hierro::Status run_post_process_defaults() {
  hierro::PostProcess settings;
  test::check(
    settings.radial_blur_strength == 0.f && settings.vignette_strength == 0.f,
    "radial blur and vignette are zero-cost by default"
  );
  test::check(
    settings.radial_blur_center == glm::vec2(0.5f, 0.5f)
      && std::abs(settings.vignette_softness - 0.45f) < 0.0001f
      && settings.vignette_color == glm::vec3(0.f),
    "radial blur and vignette defaults match the public contract"
  );
  return hierro::Ok();
}

hierro::Status run_effects_plugin_smoke() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_plugin<hierro::Effects3dPlugin>();
  HIERRO_RETURN_IF_ERROR(app.finish());

  app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );

  auto& particles = app.world().resource<hierro::Particle3dQueue>();
  hierro::Particle3dBurstDesc burst;
  burst.count = 8;
  burst.position = { 0.f, 0.f, 0.f };
  burst.speed_min = 0.5f;
  burst.speed_max = 1.f;
  burst.lifetime_min = 1.f;
  burst.lifetime_max = 1.f;
  burst.additive = true;
  particles.burst(burst);

  auto& ribbons = app.world().resource<hierro::Ribbon3dQueue>();
  std::vector<hierro::Ribbon3dPoint> points {
    { { -1.f, -1.f, 0.f }, 0.2f, { 2.f, 0.4f, 0.1f, 1.f } },
    { { 0.f, 0.5f, 0.f }, 0.4f, { 3.f, 0.6f, 0.2f, 0.8f } },
    { { 1.f, -1.f, 0.f }, 0.1f, { 1.f, 0.2f, 0.05f, 0.2f } },
  };
  ribbons.push_ribbon(points, true);

  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& stats = app.world().resource<hierro::Effects3dStats>();
  test::check(
    stats.active_particles == 8 && stats.ribbon_vertices == 12 && stats.particle_draws == 1,
    "Effects3dPlugin extracts particles and ribbons for one instanced draw"
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    app.world().resource<hierro::Effects3dStats>().ribbon_vertices == 0,
    "Effects3dPlugin retires one-frame ribbons after extraction"
  );
  return hierro::Ok();
}

} // namespace

int suite_effects3d() {
  HIERRO_EXIT_IF_ERROR(run_material_tint_extract());
  HIERRO_EXIT_IF_ERROR(run_particle_queue());
  HIERRO_EXIT_IF_ERROR(run_ribbon_queue());
  HIERRO_EXIT_IF_ERROR(run_post_process_defaults());
  HIERRO_EXIT_IF_ERROR(run_effects_plugin_smoke());
  return 0;
}
