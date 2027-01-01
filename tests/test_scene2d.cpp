#include "hierro/core/ecs/app.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/render/rhi/embedded_shaders.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/scene2d.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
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

struct CurrentPathGuard {
  std::filesystem::path previous;

  explicit CurrentPathGuard(const std::filesystem::path& next) {
    std::error_code error;
    this->previous = std::filesystem::current_path(error);
    std::filesystem::current_path(next, error);
  }

  ~CurrentPathGuard() {
    std::error_code error;
    std::filesystem::current_path(this->previous, error);
  }
};

hierro::Status run_embedded_shaders() {
  const auto embedded = hierro::find_embedded_shader("shaders/hierro_sprite_2d.spv");
  test::check(
    embedded && !embedded->empty(),
    "engine shaders register the unified embedded SPIR-V"
  );

  hierro::App registration_app;
  registration_app.add_plugin<hierro::TimePlugin>(0.016f);
  registration_app.add_plugin<hierro::TransformPlugin>();
  registration_app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
  hierro::ImageId registration_target;
  HIERRO_RETURN_IF_ERROR(add_target(registration_app, registration_target));
  registration_app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig {
    .target = registration_target });
  HIERRO_RETURN_IF_ERROR(registration_app.finish());

  const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  std::error_code filesystem_error;
  const auto directory =
    std::filesystem::temp_directory_path(filesystem_error) / ("hierro_embedded_shader_" + unique);
  if (filesystem_error) {
    return hierro::IoError("failed to locate temporary directory");
  }
  if (!std::filesystem::create_directories(directory, filesystem_error) || filesystem_error) {
    return hierro::IoError("failed to create embedded shader test directory");
  }
  {
    CurrentPathGuard guard(directory);
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::TransformPlugin>();
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 32, 32 });
    hierro::ImageId target;
    HIERRO_RETURN_IF_ERROR(add_target(app, target));
    app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target });
    app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
      world.spawn(hierro::Transform {}, hierro::Camera2d {});
      world.spawn(
        hierro::Transform {},
        hierro::Sprite { .size = { 20.f, 20.f }, .color = { 1.f, 0.2f, 0.1f, 1.f } }
      );
    });
    HIERRO_RETURN_IF_ERROR(app.update());
    auto* render = app.world().try_resource<hierro::RenderDevice>();
    if (render) {
      HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
      bool non_black = false;
      for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
        non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
          || readback.pixels[i + 2] != 0;
      }
      test::check(
        non_black,
        "Sprite2d renders from embedded SPIR-V with an empty working directory"
      );
    }
  }
  std::filesystem::remove_all(directory, filesystem_error);
  return hierro::Ok();
}

hierro::Status run_hdr_post_process() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target,
                                                                  .hdr_target = true });
  app.add_plugin<hierro::PostProcess2dPlugin>(hierro::PostProcess2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Transform {}, hierro::Camera2d {}, hierro::PostProcess2d {});
    world.spawn(
      hierro::Transform {},
      hierro::Sprite {
        .size = { 24.f, 24.f },
        .color = { 4.f, 0.5f, 0.2f, 1.f },
      }
    );
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto* targets = app.world().try_resource<hierro::Scene2dTargets>();
  test::check(
    render && targets && targets->hdr_color != hierro::ImageId{},
    "Sprite2dConfig hdr_target publishes Scene2dTargets::hdr_color"
  );
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "PostProcess2d completes an HDR bloom frame headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_post_process2d_camera_first() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target,
                                                                  .hdr_target = true });
  app.add_plugin<hierro::PostProcess2dPlugin>(hierro::PostProcess2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Camera2d {}, hierro::PostProcess2d { .enabled = false });
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto* targets = app.world().try_resource<hierro::Scene2dTargets>();
  auto* composite = render && targets ? render->graph().pass(targets->post_composite_pass) : nullptr;
  auto* bloom = render && targets ? render->graph().pass(targets->bloom_prefilter_pass) : nullptr;
  test::check(
    composite && bloom && !composite->enabled() && !bloom->enabled(),
    "PostProcess2d component disabled keeps every 2D post pass disabled"
  );

  auto view = app.world().registry().view<hierro::PostProcess2d>();
  view.get<hierro::PostProcess2d>(*view.begin()).enabled = true;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    composite->enabled() && bloom->enabled(),
    "enabling PostProcess2d on the active Camera2d enables the 2D post passes"
  );
  return hierro::Ok();
}

hierro::Status run_nearest_and_update() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 4, 4 }));
  auto& resources = renderer->resources();
  std::array<uint8_t, 4 * 4 * 4> pixels {};
  pixels.fill(32);
  HIERRO_ASSIGN_OR_RETURN(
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
  HIERRO_ASSIGN_OR_RETURN(auto handles_before, source->handles());
  pixels.fill(200);
  HIERRO_RETURN_IF_ERROR(resources.update_texture(texture, pixels));
  HIERRO_ASSIGN_OR_RETURN(auto handles_after, source->handles());
  test::check(
    handles_before.texture == handles_after.texture
      && handles_before.sampler == handles_after.sampler,
    "update_texture preserves the texture handle and descriptor slots"
  );
  return hierro::Ok();
}

hierro::Status run_camera2d() {
  const auto helpers =
    hierro::Transform::from_xy(3.f, 4.f, 5.f).with_rotation_z(0.5f).with_scale_xy(2.f, 3.f);
  test::check(
    std::abs(helpers.xy().x - 3.f) < 0.001f && std::abs(helpers.position.z - 5.f) < 0.001f
      && std::abs(helpers.rotation_z() - 0.5f) < 0.001f && std::abs(helpers.scale.x - 2.f) < 0.001f
      && std::abs(helpers.scale.y - 3.f) < 0.001f,
    "Transform 2D helpers compose xy, z rotation, and xy scale"
  );
  const hierro::Camera2d camera { .zoom = 1.75f };
  const auto transform = hierro::Transform::from_xy(12.f, -7.f).with_rotation_z(0.37f);
  const hierro::Extent2D viewport { 800, 600 };
  const auto proj = hierro::view_proj_2d(camera, transform, viewport);
  const auto center = hierro::screen_to_world_2d(camera, transform, { 400.f, 300.f }, viewport);
  test::check(
    glm::length(center - transform.xy()) < 0.001f,
    "screen_to_world_2d maps the viewport center to the camera position"
  );
  for (const glm::vec2 screen :
       { glm::vec2(0.f, 0.f), glm::vec2(800.f, 600.f), glm::vec2(137.f, 421.f) }) {
    const auto world = hierro::screen_to_world_2d(camera, transform, screen, viewport);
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

hierro::Status run_transform_hierarchy_2d() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  const auto parent =
    app.world().spawn(hierro::Transform::from_xy(10.f, 20.f), hierro::Visibility::Hidden);
  const auto child = app.world().spawn(hierro::Transform::from_xy(3.f, 4.f));
  app.world().set_parent(child, parent);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& registry = app.world().registry();
  const auto& world = registry.get<hierro::GlobalTransform>(child).matrix;
  test::check(
    std::abs(world[3][0] - 13.f) < 0.001f && std::abs(world[3][1] - 24.f) < 0.001f,
    "2D parent-child Transform propagates through GlobalTransform"
  );
  test::check(
    registry.get<hierro::InheritedVisibility>(child).visible == false,
    "2D children inherit Visibility::Hidden from their parent"
  );
  registry.get<hierro::Visibility>(parent) = hierro::Visibility::Visible;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    registry.get<hierro::InheritedVisibility>(child).visible,
    "2D visibility inheritance updates when the parent becomes visible"
  );
  return hierro::Ok();
}

hierro::Status run_pan_camera() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::PanCameraPlugin>();
  const auto camera =
    app.world().spawn(hierro::Transform {}, hierro::Camera2d { .zoom = 2.f }, hierro::PanCamera {});
  HIERRO_RETURN_IF_ERROR(app.update());

  auto& camera2d = app.world().registry().get<hierro::Camera2d>(camera);
  auto& camera_transform = app.world().registry().get<hierro::Transform>(camera);
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, false }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(camera_transform.position.y - 100.f) < 0.0001f,
    "PanCamera WASD movement is scaled by pan speed, unscaled delta, and zoom"
  );
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Released, false }
  );

  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, 1.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  const float expected_zoom = 2.f * std::exp(0.12f);
  test::check(
    std::abs(camera2d.zoom - expected_zoom) < 0.0001f,
    "PanCamera scroll zoom is exponential"
  );

  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, 100.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(camera2d.zoom <= 10.f, "PanCamera clamps maximum zoom");
  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, -100.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(camera2d.zoom >= 0.1f, "PanCamera clamps minimum zoom");

  camera2d.zoom = 1.f;
  camera_transform.position = { 0.f, 0.f, 0.f };
  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Middle, hierro::ButtonState::Pressed }
  );
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 10.f, 5.f, 10.f, 5.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(camera_transform.position.x + 10.f) < 0.0001f
      && std::abs(camera_transform.position.y - 5.f) < 0.0001f,
    "PanCamera middle-drag pans in world units"
  );
  return hierro::Ok();
}

hierro::Status run_sprite_batching() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.1f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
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
    HIERRO_ASSIGN_OR_RETURN(
      auto texture_a,
      resources.create_texture(
        "sprite_a",
        hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, white.data() }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      auto texture_b,
      resources.create_texture(
        "sprite_b",
        hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, white.data() }
      )
    );
    const auto sprite_a =
      hierro::register_texture_asset(world, texture_a, 1, 1, hierro::Format::eR8G8B8A8Unorm);
    const auto sprite_b =
      hierro::register_texture_asset(world, texture_b, 1, 1, hierro::Format::eR8G8B8A8Unorm);
    world.spawn(hierro::Transform {}, hierro::Camera2d {});
    for (uint32_t i = 0; i < 500; ++i) {
      hierro::Sprite2d sprite;
      sprite.texture = (i & 1u) != 0u ? sprite_a : sprite_b;
      sprite.size = { 2.f, 2.f };
      sprite.z_order = 0.f;
      world.spawn(
        hierro::Transform::from_xy(
          float(i % 25u) * 2.f - 25.f,
          float((i / 25u) % 20u) * 2.f - 20.f
        ),
        sprite
      );
    }
    const auto emitter = world.spawn(
      hierro::Transform::from_xy(0.f, 0.f),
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
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& stats = app.world().resource<hierro::SpriteBatchStats>();
  test::check(stats.sprite_count == 500, "bindless Sprite2d batches 500 alpha sprites");
  test::check(
    stats.draw_calls == 2 && stats.batch_count == 2,
    "Sprite2d keeps one draw for 500 alpha sprites and splits only for additive particles"
  );
  test::check(stats.particle_count == 64, "Particle2d appends its particles to the sprite queue");
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "Sprite2d renders the alpha sprite batch headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_handle_first_sprite_asset() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target });
  HIERRO_RETURN_IF_ERROR(app.finish());

  auto& world = app.world();
  constexpr std::array<uint8_t, 4> red { 255, 0, 0, 255 };
  constexpr std::array<uint8_t, 4> green { 0, 255, 0, 255 };
  HIERRO_ASSIGN_OR_RETURN(
    auto red_asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, red.data() }
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto green_asset,
    hierro::add_texture(
      world,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, green.data() }
    )
  );

  auto& texture_assets = world.resource<hierro::Assets<hierro::TextureAsset>>();
  const auto loading_texture = texture_assets.reserve();
  world.spawn(hierro::Transform {}, hierro::Camera2d {});
  world.spawn(
    hierro::Transform {},
    hierro::Sprite2d {
      .texture = loading_texture,
      .size = { 24.f, 24.f },
      .color = { 1.f, 1.f, 1.f, 1.f },
    }
  );

  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("handle-first sprite test requires RenderDevice");
  }
  const auto center_pixel = [&](const auto& readback) {
    return &readback.pixels[(size_t(H / 2) * readback.width + W / 2) * 4];
  };
  const auto read_center = [&](uint8_t& r, uint8_t& g, uint8_t& b) -> hierro::Status {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    const auto* pixel = center_pixel(readback);
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    return hierro::Ok();
  };

  HIERRO_RETURN_IF_ERROR(app.update());
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
  HIERRO_RETURN_IF_ERROR(read_center(r, g, b));
  test::check(
    r > 200 && g > 200 && b > 200,
    "Sprite2d falls back to untextured shading while its TextureAsset is loading"
  );

  texture_assets.set(
    loading_texture,
    hierro::TextureAsset { hierro::resolve_texture_handle(world, red_asset),
                           1,
                           1,
                           hierro::Format::eR8G8B8A8Unorm,
                           {} }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(read_center(r, g, b));
  test::check(
    r > 200 && g < 50 && b < 50,
    "Sprite2d resolves a loaded TextureAsset on the next frame"
  );

  texture_assets.set(
    loading_texture,
    hierro::TextureAsset { hierro::resolve_texture_handle(world, green_asset),
                           1,
                           1,
                           hierro::Format::eR8G8B8A8Unorm,
                           {} }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(read_center(r, g, b));
  test::check(
    g > 200 && r < 50 && b < 50,
    "Sprite2d picks up a hot-reloaded TextureAsset without component changes"
  );
  return hierro::Ok();
}

hierro::Status run_gizmos2d() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  hierro::Sprite2dConfig sprite_config;
  sprite_config.target = target;
  app.add_plugin<hierro::Sprite2dPlugin>(sprite_config);
  app.add_plugin<hierro::Gizmos2dPlugin>(hierro::Gizmos2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Transform {}, hierro::Camera2d {});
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
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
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
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  hierro::Sprite2dConfig config;
  config.target = target;
  app.add_plugin<hierro::Sprite2dPlugin>(config);
  app.add_plugin<hierro::Particle2dPlugin>();
  const auto emitter = app.world().spawn(
    hierro::Transform::from_xy(3.f, 4.f),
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
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto* runtime = app.world().registry().try_get<hierro::Particle2dRuntime>(emitter);
  test::check(runtime && runtime->particles.size() == 64, "Particle2d burst creates 64 particles");
  test::check(
    runtime && std::abs(runtime->particles.front().position.x - 4.f) < 0.001f
      && runtime->particles.front().position.y < 4.f,
    "Particle2d advances position from velocity and gravity"
  );

  const auto short_lived = app.world().spawn(
    hierro::Transform {},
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
  HIERRO_RETURN_IF_ERROR(app.update());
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

struct TestBackground2d {
  using UniformData = glm::vec4;

  std::filesystem::path shader_path() const {
    return "shaders/test_material_2d.spv";
  }

  UniformData uniform_data(hierro::ResourceManager&) const {
    return { 0.1f, 0.2f, 0.5f, 1.f };
  }
};

struct TestForeground2d {
  using UniformData = glm::vec4;

  std::filesystem::path shader_path() const {
    return "shaders/test_material_2d.spv";
  }

  UniformData uniform_data(hierro::ResourceManager&) const {
    return { 0.7f, 0.2f, 0.1f, 1.f };
  }
};

hierro::Status run_material2d() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Material2dPlugin<TestMaterial2d>>(target);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto& materials = world.ensure_resource<hierro::Assets<TestMaterial2d>>();
    const auto material = materials.add(TestMaterial2d {});
    world.spawn(hierro::Transform {}, hierro::Camera2d {});
    world.spawn(
      hierro::Transform {},
      hierro::Quad2d<TestMaterial2d> {
        .material = material,
        .size = { 32.f, 32.f },
      }
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "Material2dPlugin creates a headless render graph pass");
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "Material2dPlugin renders a custom Quad2d material");
  }
  return hierro::Ok();
}

hierro::Status run_material2d_hdr() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target,
                                                                  .hdr_target = true });
  app.add_plugin<hierro::Material2dPlugin<TestMaterial2d>>(target);
  app.add_plugin<hierro::PostProcess2dPlugin>(hierro::PostProcess2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto& materials = world.ensure_resource<hierro::Assets<TestMaterial2d>>();
    const auto material = materials.add(TestMaterial2d {});
    world.spawn(hierro::Transform {}, hierro::Camera2d {}, hierro::PostProcess2d {});
    world.spawn(
      hierro::Transform {},
      hierro::Quad2d<TestMaterial2d> {
        .material = material,
        .size = { 32.f, 32.f },
      }
    );
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto* targets = app.world().try_resource<hierro::Scene2dTargets>();
  test::check(
    render && targets && targets->hdr_color != hierro::ImageId{},
    "Material2dPlugin can target Scene2dTargets::hdr_color"
  );
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "Material2dPlugin renders into the HDR target before PostProcess2d");
  }
  return hierro::Ok();
}

hierro::Status run_shape2d_batching() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Transform {}, hierro::Camera2d {});
    world.spawn(
      hierro::Transform::from_xy(-24.f, 0.f),
      hierro::Sprite { .size = { 8.f, 8.f }, .color = { 1.f, 1.f, 1.f, 1.f } }
    );
    world.spawn(
      hierro::Transform::from_xy(-16.f, 16.f),
      hierro::Shape2d::circle(5.f, { 1.f, 0.f, 0.f, 1.f })
    );
    world.spawn(
      hierro::Transform::from_xy(0.f, 16.f),
      hierro::Shape2d::rounded_rect({ 12.f, 8.f }, 3.f, { 0.f, 1.f, 0.f, 1.f })
    );
    world.spawn(
      hierro::Transform::from_xy(16.f, 16.f),
      hierro::Shape2d::capsule({ 0.f, 0.f }, { 10.f, 0.f }, 3.f, { 0.f, 0.f, 1.f, 1.f })
    );
    world.spawn(
      hierro::Transform::from_xy(-16.f, -16.f),
      hierro::Shape2d::diamond({ 12.f, 12.f }, { 1.f, 1.f, 0.f, 1.f })
    );
    world.spawn(
      hierro::Transform::from_xy(0.f, -16.f),
      hierro::Shape2d::arc(8.f, 3.f, 0.f, 2.5f, { 1.f, 0.f, 1.f, 1.f })
    );
    auto glow = hierro::Shape2d::glow(10.f, { 0.2f, 0.8f, 1.f, 1.f });
    glow.blend = hierro::BlendMode::eAlpha;
    world.spawn(hierro::Transform::from_xy(16.f, -16.f), glow);
  });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    auto* queue = world.try_resource<hierro::Shape2dQueue>();
    if (!queue) {
      return;
    }
    queue->line({ -24.f, -24.f }, { 24.f, -24.f }, 2.f, { 1.f, 0.5f, 0.f, 1.f });
    queue->glow({ 0.f, 0.f }, 14.f, { 0.4f, 0.6f, 1.f, 1.f }, 0.f, 4.5f, hierro::BlendMode::eAlpha);
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto* stats = app.world().try_resource<hierro::SpriteBatchStats>();
  test::check(
    stats && stats->draw_calls == 1,
    "Sprite, six SDF shapes and queued shapes share one alpha batch"
  );
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(target));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "SDF Shape2d and Shape2dQueue render headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_hdr_ordering_with_ui() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  hierro::ImageId target;
  HIERRO_RETURN_IF_ERROR(add_target(app, target));
  app.add_plugin<hierro::Sprite2dPlugin>(hierro::Sprite2dConfig { .target = target,
                                                                  .hdr_target = true });
  app.add_plugin<hierro::Material2dPlugin<TestBackground2d>>(
    target,
    glm::vec4(0.f, 0.f, 0.f, 1.f),
    hierro::Material2dLayer::Background
  );
  app.add_plugin<hierro::Material2dPlugin<TestForeground2d>>(
    target,
    glm::vec4(0.f, 0.f, 0.f, 1.f),
    hierro::Material2dLayer::Foreground
  );
  app.add_plugin<hierro::Gizmos2dPlugin>(hierro::Gizmos2dConfig { .target = target });
  app.add_plugin<hierro::PostProcess2dPlugin>(hierro::PostProcess2dConfig { .target = target });
  hierro::UiRenderConfig ui_config;
  ui_config.target = target;
  app.add_plugin<hierro::UiRenderPlugin>(ui_config);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(hierro::Transform {}, hierro::Camera2d {}, hierro::PostProcess2d {});
    auto& backgrounds = world.ensure_resource<hierro::Assets<TestBackground2d>>();
    auto& foregrounds = world.ensure_resource<hierro::Assets<TestForeground2d>>();
    world.spawn(
      hierro::Transform {},
      hierro::Quad2d<TestBackground2d> {
        .material = backgrounds.add(TestBackground2d {}),
        .size = { 64.f, 64.f },
      }
    );
    world.spawn(
      hierro::Transform {},
      hierro::Quad2d<TestForeground2d> {
        .material = foregrounds.add(TestForeground2d {}),
        .size = { 32.f, 32.f },
      }
    );
    world.spawn(
      hierro::Transform {},
      hierro::Sprite { .size = { 16.f, 16.f }, .color = { 1.f, 1.f, 1.f, 1.f } }
    );
  });
  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto* targets = app.world().try_resource<hierro::Scene2dTargets>();
  test::check(
    render && targets && targets->hdr_color != hierro::ImageId{}
      && targets->final_color != hierro::ImageId{},
    "HDR background/foreground materials and UI blur passes compile without a cycle"
  );
  return hierro::Ok();
}

hierro::Status run_compute_canvas2d() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  app.add_plugin<hierro::ComputeCanvas2dPlugin>(hierro::ComputeCanvas2dConfig {
    .extent = { 32, 32 },
    .shader_path = "shaders/compute_canvas_2d.spv",
  });
  for (uint32_t frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto* targets = app.world().try_resource<hierro::ComputeCanvas2dTargets>();
    test::check(
      targets && targets->current_output != hierro::ImageId{},
      "ComputeCanvas2dPlugin repeatedly publishes its ping-pong image"
    );
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  const auto* targets = app.world().try_resource<hierro::ComputeCanvas2dTargets>();
  if (render && targets) {
    test::check(
      targets->current_output != hierro::ImageId{}
        && render->graph().is_initialized(targets->current_output),
      "ComputeCanvas2dPlugin runs the alternate compute canvas frames headlessly"
    );
  }
  return hierro::Ok();
}

} // namespace

int suite_scene2d() {
  HIERRO_EXIT_IF_ERROR(run_embedded_shaders());
  HIERRO_EXIT_IF_ERROR(run_hdr_post_process());
  HIERRO_EXIT_IF_ERROR(run_post_process2d_camera_first());
  HIERRO_EXIT_IF_ERROR(run_nearest_and_update());
  HIERRO_EXIT_IF_ERROR(run_camera2d());
  HIERRO_EXIT_IF_ERROR(run_transform_hierarchy_2d());
  HIERRO_EXIT_IF_ERROR(run_pan_camera());
  HIERRO_EXIT_IF_ERROR(run_sprite_batching());
  HIERRO_EXIT_IF_ERROR(run_handle_first_sprite_asset());
  HIERRO_EXIT_IF_ERROR(run_gizmos2d());
  HIERRO_EXIT_IF_ERROR(run_particles());
  HIERRO_EXIT_IF_ERROR(run_material2d());
  HIERRO_EXIT_IF_ERROR(run_material2d_hdr());
  HIERRO_EXIT_IF_ERROR(run_shape2d_batching());
  HIERRO_EXIT_IF_ERROR(run_hdr_ordering_with_ui());
  HIERRO_EXIT_IF_ERROR(run_compute_canvas2d());
  return 0;
}
