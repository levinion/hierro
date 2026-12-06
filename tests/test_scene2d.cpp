#include "hierro/core/app.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene2d.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "check.hpp"

namespace {

hierro::Status add_target(hierro::App& app, hierro::ImageId& target) {
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("scene2d test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  target = hierro::ImageId { 1 };
  return hierro::Ok();
}

hierro::Status run_nearest_and_update() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 4, 4 }));
  auto& resources = renderer->resources();
  std::array<uint8_t, 4 * 4 * 4> pixels {};
  pixels.fill(32);
  ASSIGN_OR_RETURN(
    auto texture,
    resources.create_texture(
      "nearest_canvas",
      hierro::TextureDesc {
        .width = 4,
        .height = 4,
        .format = hierro::Format::eR8G8B8A8Unorm,
        .data = pixels.data(),
        .filter = hierro::TextureFilter::eNearest,
      }
    )
  );
  auto* source = resources.get(texture);
  test::check(source && source->info().width == 4, "nearest texture creates with retained shape");
  ASSIGN_OR_RETURN(auto handles_before, source->handles());
  pixels.fill(200);
  RETURN_IF_ERROR(resources.update_texture(texture, pixels));
  ASSIGN_OR_RETURN(auto handles_after, source->handles());
  test::check(
    handles_before.texture == handles_after.texture
      && handles_before.sampler == handles_after.sampler,
    "update_texture preserves the texture handle and descriptor slots"
  );
  return hierro::Ok();
}

hierro::Status run_camera2d() {
  hierro::Camera2d camera;
  camera.position = { 12.f, -7.f };
  camera.zoom = 1.75f;
  camera.rotation = 0.37f;
  const hierro::Extent2D viewport { 800, 600 };
  const auto proj = hierro::view_proj_2d(camera, viewport);
  const auto center = hierro::screen_to_world_2d(camera, { 400.f, 300.f }, viewport);
  test::check(
    glm::length(center - camera.position) < 0.001f,
    "screen_to_world_2d maps the viewport center to the camera position"
  );
  for (const glm::vec2 screen :
       { glm::vec2(0.f, 0.f), glm::vec2(800.f, 600.f), glm::vec2(137.f, 421.f) }) {
    const auto world = hierro::screen_to_world_2d(camera, screen, viewport);
    const auto clip = proj * glm::vec4(world, 0.f, 1.f);
    const glm::vec2 round_trip(
      (clip.x * 0.5f + 0.5f) * float(viewport.width),
      (clip.y * 0.5f + 0.5f) * float(viewport.height)
    );
    test::check(
      glm::length(round_trip - screen) < 0.02f,
      "screen_to_world_2d round-trips camera position, zoom and rotation"
    );
  }
  return hierro::Ok();
}

hierro::Status run_sprite_batching() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.1f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  RETURN_IF_ERROR(add_target(app, target));
  hierro::Sprite2dConfig config;
  config.target = target;
  app.add_plugin<hierro::Sprite2dPlugin>(config);
  app.add_plugin<hierro::Particle2dPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("sprite batching test requires RenderPlugin");
    }
    auto& resources = render->resources();
    const std::array<uint8_t, 4> white { 255, 255, 255, 255 };
    ASSIGN_OR_RETURN(
      auto texture_a,
      resources.create_texture(
        "sprite_a",
        hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, white.data() }
      )
    );
    ASSIGN_OR_RETURN(
      auto texture_b,
      resources.create_texture(
        "sprite_b",
        hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, white.data() }
      )
    );
    world.spawn(hierro::Camera2d {});
    for (uint32_t i = 0; i < 500; ++i) {
      hierro::Sprite sprite;
      sprite.texture = (i & 1u) != 0u ? texture_a : texture_b;
      sprite.size = { 2.f, 2.f };
      sprite.z_order = 0.f;
      world.spawn(
        hierro::Transform2d {
          .position = { float(i % 25u) * 2.f - 25.f, float((i / 25u) % 20u) * 2.f - 20.f },
        },
        sprite
      );
    }
    const auto emitter = world.spawn(
      hierro::Transform2d { .position = { 0.f, 0.f } },
      hierro::ParticleEmitter2d {
        .active = true,
        .emit_rate = 0.f,
        .max_particles = 128,
        .lifetime_min = 1.f,
        .lifetime_max = 1.f,
        .speed_min = 0.f,
        .speed_max = 0.f,
        .gravity = { 0.f, 0.f },
        .z_order = 2.f,
        .texture = {},
      }
    );
    world.registry().get<hierro::ParticleEmitter2d>(emitter).burst(64);
    return hierro::Ok();
  });
  RETURN_IF_ERROR(app.update());
  const auto& stats = app.world().resource<hierro::SpriteBatchStats>();
  test::check(stats.sprite_count == 500, "bindless Sprite2d batches 500 alpha sprites");
  test::check(
    stats.draw_calls == 2 && stats.batch_count == 2,
    "Sprite2d keeps one draw for 500 alpha sprites and splits only for additive particles"
  );
  test::check(stats.particle_count == 64, "Particle2d appends its particles to the sprite queue");
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (render) {
    ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
      non_black = non_black || snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0
        || snapshot.pixels[i + 2] != 0;
    }
    test::check(non_black, "Sprite2d renders the alpha sprite batch headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_gizmos2d() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  RETURN_IF_ERROR(add_target(app, target));
  hierro::Sprite2dConfig sprite_config;
  sprite_config.target = target;
  app.add_plugin<hierro::Sprite2dPlugin>(sprite_config);
  app.add_plugin<hierro::Gizmos2dPlugin>(hierro::Gizmos2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Camera2d {});
  });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    auto* gizmos = world.try_resource<hierro::Gizmos2d>();
    if (!gizmos) {
      return;
    }
    gizmos->line({ -10.f, -10.f }, { 10.f, 10.f }, { 1.f, 0.f, 0.f, 1.f });
    gizmos->rect({ 0.f, 0.f }, { 12.f, 8.f }, { 0.f, 1.f, 0.f, 1.f });
    gizmos->circle({ 0.f, 0.f }, 6.f, { 0.f, 0.5f, 1.f, 1.f }, 16);
    gizmos->grid({ -12.f, -12.f }, { 4, 4 }, 6.f, { 1.f, 1.f, 1.f, 0.5f });
  });
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (render) {
    ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
      non_black = non_black || snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0
        || snapshot.pixels[i + 2] != 0;
    }
    test::check(non_black, "Gizmos2d renders batched line primitives headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_particles() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.1f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  RETURN_IF_ERROR(add_target(app, target));
  hierro::Sprite2dConfig config;
  config.target = target;
  app.add_plugin<hierro::Sprite2dPlugin>(config);
  app.add_plugin<hierro::Particle2dPlugin>();
  const auto emitter = app.world().spawn(
    hierro::Transform2d { .position = { 3.f, 4.f } },
    hierro::ParticleEmitter2d {
      .active = true,
      .emit_rate = 0.f,
      .max_particles = 128,
      .lifetime_min = 1.f,
      .lifetime_max = 1.f,
      .speed_min = 10.f,
      .speed_max = 10.f,
      .direction_rad = 0.f,
      .spread_rad = 0.f,
      .gravity = { 0.f, -10.f },
      .start_color = { 1.f, 1.f, 1.f, 1.f },
      .end_color = { 1.f, 0.f, 0.f, 0.f },
      .start_size = 4.f,
      .end_size = 1.f,
      .blend = hierro::BlendMode::eAdditive,
      .z_order = 2.f,
    }
  );
  app.world().registry().get<hierro::ParticleEmitter2d>(emitter).burst(64);
  RETURN_IF_ERROR(app.update());
  const auto* runtime = app.world().registry().try_get<hierro::Particle2dRuntime>(emitter);
  test::check(runtime && runtime->particles.size() == 64, "Particle2d burst creates 64 particles");
  test::check(
    runtime && std::abs(runtime->particles.front().position.x - 4.f) < 0.001f
      && runtime->particles.front().position.y < 4.f,
    "Particle2d advances position from velocity and gravity"
  );

  const auto short_lived = app.world().spawn(
    hierro::Transform2d {},
    hierro::ParticleEmitter2d {
      .active = true,
      .emit_rate = 0.f,
      .max_particles = 8,
      .lifetime_min = 0.01f,
      .lifetime_max = 0.01f,
      .speed_min = 0.f,
      .speed_max = 0.f,
      .gravity = { 0.f, 0.f },
      .z_order = 3.f,
    }
  );
  app.world().registry().get<hierro::ParticleEmitter2d>(short_lived).burst(8);
  RETURN_IF_ERROR(app.update());
  const auto* short_runtime =
    app.world().registry().try_get<hierro::Particle2dRuntime>(short_lived);
  test::check(
    short_runtime && short_runtime->particles.empty(),
    "Particle2d recycles particles after their lifetime"
  );
  return hierro::Ok();
}

struct TestMaterial2d {
  using UniformData = glm::vec4;

  std::filesystem::path shader_path() const {
    return "shaders/test_material_2d.spv";
  }

  UniformData uniform_data(hierro::ResourceManager&) const {
    return { 0.2f, 0.8f, 0.3f, 1.f };
  }
};

hierro::Status run_material2d() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Material2dPlugin<TestMaterial2d>>(target);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto& materials = world.ensure_resource<hierro::Assets<TestMaterial2d>>();
    const auto material = materials.add(TestMaterial2d {});
    world.spawn(hierro::Camera2d {});
    world.spawn(
      hierro::Transform2d {},
      hierro::Quad2d<TestMaterial2d> {
        .material = material,
        .size = { 32.f, 32.f },
      }
    );
    return hierro::Ok();
  });
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "Material2dPlugin creates a headless render graph pass");
  if (render) {
    ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
      non_black = non_black || snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0
        || snapshot.pixels[i + 2] != 0;
    }
    test::check(non_black, "Material2dPlugin renders a custom Quad2d material");
  }
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_nearest_and_update());
  EXIT_IF_ERROR(run_camera2d());
  EXIT_IF_ERROR(run_sprite_batching());
  EXIT_IF_ERROR(run_gizmos2d());
  EXIT_IF_ERROR(run_particles());
  EXIT_IF_ERROR(run_material2d());
  return test::report();
}
