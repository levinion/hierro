#include "hierro/core.hpp"
#include "hierro/hierro.hpp"
#include "hierro/scene.hpp"
#include "hierro/scene/culling_stats.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <iterator>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

struct SceneUbo {
  glm::mat4 model { 1.f };
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
};

struct ScenePush {
  hierro::GpuAddress verts = 0;
  hierro::GpuAddress indices = 0;
  hierro::GpuAddress ubo = 0;
  alignas(16) glm::vec4 base_color { 1.f };
};

hierro::MeshData make_triangle() {
  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-0.25f, -0.25f, 0.f), glm::vec3(1.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(0.25f, -0.25f, 0.f), glm::vec3(1.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(0.f, 0.25f, 0.f), glm::vec3(1.f), glm::vec2(0.5f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  return mesh;
}

hierro::ImageId add_test_color_target(hierro::App& app) {
  const hierro::ImageId target { 1 };
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("test target requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  return target;
}

void add_scene_render_plugins(
  hierro::App& app,
  hierro::ImageId target,
  bool shadows = false,
  bool skybox = false,
  uint32_t shadow_resolution = 2048,
  uint32_t shadow_cascades = 1
) {
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  if (shadows) {
    hierro::CascadedShadowConfig shadow_config;
    shadow_config.resolution = shadow_resolution;
    shadow_config.cascade_count = shadow_cascades;
    app.add_plugin<hierro::CascadedShadowPlugin>(shadow_config);
  }
  hierro::ForwardPbrConfig forward_config;
  forward_config.target = target;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward_config);
  if (skybox) {
    app.add_plugin<hierro::SkyboxPlugin>();
  }
}

bool near(float a, float b) {
  return std::abs(a - b) < 0.0001f;
}

bool matrix_near(const glm::mat4& a, const glm::mat4& b) {
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      if (!near(a[column][row], b[column][row])) {
        return false;
      }
    }
  }
  return true;
}

struct IntegrationState {
  hierro::ImageId color = hierro::INVALID_IMAGE_ID;
};

hierro::Status setup_plugin_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("plugin integration requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("triangle", make_triangle()));

  auto& registry = world.registry();
  const auto camera = world.spawn();
  registry.emplace<hierro::Transform>(camera);
  registry.emplace<hierro::WorldTransform>(camera);
  registry.get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  registry.emplace<hierro::Camera>(camera);

  for (float x : { -0.35f, 0.35f }) {
    const auto entity = world.spawn();
    registry.emplace<hierro::Transform>(entity);
    registry.emplace<hierro::WorldTransform>(entity);
    registry.get<hierro::Transform>(entity).position = { x, 0.f, 0.f };
    registry.emplace<hierro::MeshRenderer>(
      entity,
      hierro::MeshRenderer {
        mesh,
        {},
        x < 0.f ? glm::vec4(1.f, 0.f, 0.f, 1.f) : glm::vec4(0.f, 1.f, 0.f, 1.f),
        true,
      }
    );
  }

  auto& graph = render->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("plugin_scene").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene_mesh.spv"));
  const auto* world_ptr = &world;
  pass.on_execute([world_ptr](hierro::RenderContext& ctx) -> hierro::Status {
    const auto& camera = world_ptr->resource<hierro::FrameCamera>();
    const auto& draws = world_ptr->resource<hierro::FrameDraws>();
    for (const auto& draw : draws.items) {
      SceneUbo ubo { draw.model, camera.view, camera.proj };
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(ScenePush { draw.mesh.verts, draw.mesh.indices, ubo_address, draw.base_color });
      ctx.draw(draw.mesh.index_count);
    }
    return hierro::Ok();
  });
  world.insert_resource<IntegrationState>(IntegrationState { color });
  return hierro::Ok();
}

struct MeshPluginState {
  entt::entity entity = entt::null;
};

hierro::Status setup_mesh_plugin_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("mesh plugin test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("triangle", make_triangle()));

  world.spawn(hierro::Transform { .position = { 0.f, 0.f, 2.f } }, hierro::Camera {});

  entt::entity first = entt::null;
  for (float x : { -0.35f, 0.35f }) {
    const auto entity = world.spawn(
      hierro::Transform { .position = { x, 0.f, 0.f } },
      hierro::MeshRenderer {
        mesh,
        {},
        x < 0.f ? glm::vec4(1.f, 0.f, 0.f, 1.f) : glm::vec4(0.f, 1.f, 0.f, 1.f),
        true,
      }
    );
    if (first == entt::null) {
      first = entity;
    }
  }
  world.spawn(hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 3.f });
  world.insert_resource<MeshPluginState>(MeshPluginState { first });
  return hierro::Ok();
}

hierro::Status run_assets() {
  hierro::Assets<hierro::StandardMaterial> assets;
  hierro::StandardMaterial red;
  red.base_color = { 1.f, 0.f, 0.f, 1.f };
  auto handle = assets.add(red);
  test::check(assets.size() == 1, "Assets::add increases size");
  test::check(assets.get(handle) != nullptr, "Assets::get resolves a live handle");
  test::check(assets.remove(handle), "Assets::remove destroys a live handle");
  test::check(!assets.remove(handle), "Assets::remove rejects a stale handle");
  test::check(assets.get(handle) == nullptr, "Assets::get rejects a stale handle");

  auto replacement = assets.add(hierro::StandardMaterial {});
  test::check(replacement.index == handle.index, "Assets reuses a freed slot");
  test::check(replacement.generation > handle.generation, "Assets increments the generation");
  test::check(assets.size() == 1, "Assets reports live asset count");
  return hierro::Ok();
}

hierro::Status setup_pbr_scene(hierro::World& world) {
  world.resource<hierro::Environment>().ibl_intensity = 0.f;
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("PBR test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("cube", hierro::MeshData::cube()));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();

  hierro::StandardMaterial rough_red;
  rough_red.base_color = { 0.8f, 0.05f, 0.05f, 1.f };
  rough_red.roughness = 0.9f;
  hierro::StandardMaterial metal_blue;
  metal_blue.base_color = { 0.05f, 0.15f, 0.8f, 1.f };
  metal_blue.metallic = 1.f;
  metal_blue.roughness = 0.1f;
  const auto red_handle = materials.add(rough_red);
  const auto blue_handle = materials.add(metal_blue);

  auto& registry = world.registry();
  for (auto [x, material] :
       { std::pair { -0.75f, red_handle }, std::pair { 0.75f, blue_handle } }) {
    world.spawn(
      hierro::Transform { .position = { x, 0.f, 0.f } },
      hierro::MeshRenderer { mesh, {}, {}, true, material }
    );
  }
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight light;
  light.direction = { 0.f, 0.f, -1.f };
  light.intensity = 3.f;
  light.cast_shadows = false;
  world.spawn(light);
  (void)registry;
  return hierro::Ok();
}

hierro::Status run_pbr_materials() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_pbr_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(color));
  uint32_t red_pixels = 0;
  uint32_t blue_pixels = 0;
  for (size_t i = 0; i < snapshot.pixels.size(); i += 4) {
    const auto r = snapshot.pixels[i + 0];
    const auto b = snapshot.pixels[i + 2];
    if (r > 50 && r > b + 20) {
      ++red_pixels;
    }
    if (b > 50 && b > r + 20) {
      ++blue_pixels;
    }
  }
  test::check(red_pixels > 10, "rough red material renders red pixels");
  test::check(blue_pixels > 10, "metallic blue material renders blue pixels");
  return hierro::Ok();
}

hierro::Status setup_shadow_scene(hierro::World& world) {
  world.resource<hierro::Environment>().ibl_intensity = 0.f;
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("shadow test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto plane, render->resources().add_mesh("plane", hierro::MeshData::quad()));
  ASSIGN_OR_RETURN(auto cube, render->resources().add_mesh("cube", hierro::MeshData::cube()));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial gray;
  gray.base_color = { 0.65f, 0.65f, 0.65f, 1.f };
  gray.roughness = 0.9f;
  const auto material = materials.add(gray);

  auto floor = hierro::Transform {};
  floor.position = { 0.f, -1.f, 0.f };
  floor.rotation = glm::angleAxis(glm::radians(-90.f), glm::vec3(1.f, 0.f, 0.f));
  floor.scale = { 8.f, 8.f, 8.f };
  world.spawn(floor, hierro::MeshRenderer { plane, {}, {}, true, material });
  world.spawn(
    hierro::Transform { .position = { 0.f, 1.f, 0.f }, .scale = { 0.8f, 0.8f, 0.8f } },
    hierro::MeshRenderer { cube, {}, {}, true, material }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 3.f, 5.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  hierro::DirectionalLight light;
  light.direction = { -0.4f, -1.f, -0.2f };
  light.intensity = 3.f;
  light.shadow_max_distance = 20.f;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status run_shadow_map_layers(uint32_t cascade_count) {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, true, false, 512, cascade_count);
  app.add_system(hierro::Stage::Startup, setup_shadow_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  ASSIGN_OR_RETURN(auto shadowed, render->get_renderer().snapshot(color));

  app.world().registry().view<hierro::DirectionalLight>().each([](hierro::DirectionalLight& light) {
    light.cast_shadows = false;
  });
  RETURN_IF_ERROR(app.update());
  ASSIGN_OR_RETURN(auto lit, render->get_renderer().snapshot(color));

  int max_drop = 0;
  size_t lit_pixels = 0;
  for (size_t i = 0; i < shadowed.pixels.size() && i + 2 < lit.pixels.size(); i += 4) {
    const int shadow_luma = shadowed.pixels[i] + shadowed.pixels[i + 1] + shadowed.pixels[i + 2];
    const int lit_luma = lit.pixels[i] + lit.pixels[i + 1] + lit.pixels[i + 2];
    max_drop = std::max(max_drop, lit_luma - shadow_luma);
    if (lit_luma > 120) {
      ++lit_pixels;
    }
  }
  test::check(
    lit_pixels > 10,
    cascade_count == 1 ? "shadow test has a lit ground region"
                       : "cascaded shadow test has a lit ground region"
  );
  test::check(
    max_drop > 20,
    cascade_count == 1 ? "shadow map darkens the occluded ground region"
                       : "cascaded shadow maps darken the occluded ground region"
  );
  return hierro::Ok();
}

hierro::Status run_shadow_map() {
  RETURN_IF_ERROR(run_shadow_map_layers(1));
  RETURN_IF_ERROR(run_shadow_map_layers(4));
  return hierro::Ok();
}

hierro::Status run_forward_pbr_plugin() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });

  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "Forward PBR test has RenderDevice");

  auto& state = app.world().resource<MeshPluginState>();
  test::check(
    app.world().registry().all_of<hierro::WorldTransform>(state.entity),
    "world.spawn(Transform, MeshRenderer) auto-completes WorldTransform"
  );
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(color));
  const auto pixel = [&snapshot](uint32_t x, uint32_t y, uint32_t channel) {
    return snapshot.pixels[(size_t(y) * snapshot.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 140 && pixel(18, 32, 1) < 80;
  const bool right_green = pixel(46, 32, 1) > 140 && pixel(46, 32, 0) < 80;
  test::check(left_red, "Forward PBR renders the left scene draw");
  test::check(right_green, "Forward PBR renders the right scene draw");
  return hierro::Ok();
}

hierro::Status run_plugin_integration() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_system(hierro::Stage::Startup, setup_plugin_scene);
  RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "RenderPlugin installs RenderDevice");
  const auto& state = app.world().resource<IntegrationState>();
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(state.color));
  const auto pixel = [&snapshot](uint32_t x, uint32_t y, uint32_t channel) {
    return snapshot.pixels[(size_t(y) * snapshot.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 200 && pixel(18, 32, 1) < 50;
  const bool right_green = pixel(46, 32, 1) > 200 && pixel(46, 32, 0) < 50;
  test::check(left_red, "plugin scene extracts and renders the left draw");
  test::check(right_green, "plugin scene extracts and renders the right draw");
  return hierro::Ok();
}

hierro::Status run_hierarchy_and_cycle() {
  hierro::Scene scene;
  const auto parent = scene.create_entity("parent");
  const auto child = scene.create_entity("child");
  auto& parent_transform = scene.registry().get<hierro::Transform>(parent);
  parent_transform.position = { 1.f, 2.f, 3.f };
  parent_transform.rotation = glm::angleAxis(glm::radians(30.f), glm::vec3(0.f, 1.f, 0.f));
  parent_transform.scale = { 2.f, 1.f, 1.f };
  auto& child_transform = scene.registry().get<hierro::Transform>(child);
  child_transform.position = { 0.f, 1.f, 0.f };
  child_transform.rotation = glm::angleAxis(glm::radians(-20.f), glm::vec3(1.f, 0.f, 0.f));
  child_transform.scale = { 0.5f, 0.5f, 0.5f };
  scene.registry().emplace<hierro::Parent>(child, hierro::Parent { parent });

  scene.update_transforms();
  const auto expected = parent_transform.matrix() * child_transform.matrix();
  const auto actual = scene.registry().get<hierro::WorldTransform>(child).matrix;
  test::check(matrix_near(expected, actual), "parent-child WorldTransform composition");

  const auto look =
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f });
  const auto forward = look.rotation * glm::vec3(0.f, 0.f, -1.f);
  test::check(
    glm::length(forward - glm::vec3(0.f, 0.f, -1.f)) < 0.0001f,
    "Transform::looking_at points its forward axis at the target"
  );

  const auto a = scene.create_entity("cycle_a");
  const auto b = scene.create_entity("cycle_b");
  scene.registry().emplace<hierro::Parent>(a, hierro::Parent { b });
  scene.registry().emplace<hierro::Parent>(b, hierro::Parent { a });
  scene.update_transforms();
  const auto cycle_matrix = scene.registry().get<hierro::WorldTransform>(a).matrix;
  bool finite = true;
  for (int column = 0; column < 4 && finite; ++column) {
    for (int row = 0; row < 4; ++row) {
      if (!std::isfinite(cycle_matrix[column][row])) {
        finite = false;
        break;
      }
    }
  }
  test::check(finite, "cyclic parent links terminate with finite transforms");
  return hierro::Ok();
}

hierro::Status run_fly_camera() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::FlyCameraPlugin>();
  const auto camera = app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::FlyCamera {}
  );

  RETURN_IF_ERROR(app.update());
  auto& transform = app.world().registry().get<hierro::Transform>(camera);
  const auto initial_forward = glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
  test::check(
    glm::length(initial_forward - glm::vec3(0.f, 0.f, -1.f)) < 0.0001f,
    "FlyCamera preserves the looking_at initial direction"
  );
  const auto start = transform.position;

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, false }
  );
  RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(transform.position.z - (start.z - 2.f)) < 0.0001f,
    "FlyCamera moves forward by move_speed * delta_seconds"
  );

  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Right, hierro::ButtonState::Pressed }
  );
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 100.f, 0.f, 100.f, 0.f }
  );
  RETURN_IF_ERROR(app.update());
  const auto turned_forward = glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
  test::check(turned_forward.x > 0.f, "FlyCamera turns right for positive mouse dx");

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::Escape, hierro::ButtonState::Pressed, false }
  );
  RETURN_IF_ERROR(app.update());
  test::check(app.should_exit(), "FlyCamera Escape sends AppExit");
  return hierro::Ok();
}

hierro::Status run_transform_plugin() {
  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();

  auto& registry = app.world().registry();
  const auto parent = app.world().spawn();
  registry.emplace<hierro::Transform>(parent);
  registry.emplace<hierro::WorldTransform>(parent);
  registry.get<hierro::Transform>(parent).position = { 1.f, 0.f, 0.f };

  const auto child = app.world().spawn();
  registry.emplace<hierro::Transform>(child);
  registry.emplace<hierro::WorldTransform>(child);
  registry.get<hierro::Transform>(child).position = { 0.f, 2.f, 0.f };
  registry.emplace<hierro::Parent>(child, hierro::Parent { parent });

  RETURN_IF_ERROR(app.update());
  const auto expected = registry.get<hierro::Transform>(parent).matrix()
    * registry.get<hierro::Transform>(child).matrix();
  const auto actual = registry.get<hierro::WorldTransform>(child).matrix;
  test::check(
    matrix_near(expected, actual),
    "TransformPlugin updates WorldTransform in PostUpdate"
  );
  return hierro::Ok();
}

hierro::Status run_extract_filtering() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::Scene scene;
  auto& resources = renderer->resources();

  ASSIGN_OR_RETURN(auto mesh, resources.add_mesh("triangle", make_triangle()));
  ASSIGN_OR_RETURN(auto stale_mesh, resources.add_mesh("stale", make_triangle()));
  RETURN_IF_ERROR(resources.destroy(stale_mesh));

  const auto camera_entity = scene.create_entity("camera");
  scene.registry().emplace<hierro::Camera>(camera_entity);

  const auto visible = scene.create_entity("visible");
  scene.registry().emplace<hierro::MeshRenderer>(
    visible,
    hierro::MeshRenderer { mesh, {}, { 1.f, 0.f, 0.f, 1.f }, true }
  );

  const auto hidden = scene.create_entity("hidden");
  scene.registry().emplace<hierro::MeshRenderer>(
    hidden,
    hierro::MeshRenderer { mesh, {}, { 0.f, 1.f, 0.f, 1.f }, false }
  );

  const auto stale = scene.create_entity("stale");
  scene.registry().emplace<hierro::MeshRenderer>(
    stale,
    hierro::MeshRenderer { stale_mesh, {}, { 0.f, 0.f, 1.f, 1.f }, true }
  );

  RETURN_IF_ERROR(hierro::extract_scene(scene, resources, 1.f));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  test::check(draws.items.size() == 1, "extract skips hidden and stale mesh entities");
  test::check(
    !draws.items.empty() && draws.items.front().mesh.index_count == 3,
    "extract resolves a MeshAddress for visible entities"
  );
  return hierro::Ok();
}

hierro::Status run_end_to_end() {
  constexpr uint32_t W = 64, H = 64;
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  hierro::Scene scene;
  auto& resources = renderer->resources();

  ASSIGN_OR_RETURN(auto mesh, resources.add_mesh("triangle", make_triangle()));
  const auto camera = scene.create_entity("camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  for (float x : { -0.35f, 0.35f }) {
    const auto entity = scene.create_entity();
    scene.registry().get<hierro::Transform>(entity).position = { x, 0.f, 0.f };
    scene.registry().emplace<hierro::MeshRenderer>(
      entity,
      hierro::MeshRenderer {
        mesh,
        {},
        x < 0.f ? glm::vec4(1.f, 0.f, 0.f, 1.f) : glm::vec4(0.f, 1.f, 0.f, 1.f),
        true,
      }
    );
  }
  const auto light_entity = scene.create_entity("light");
  scene.registry().emplace<hierro::DirectionalLight>(light_entity);

  RETURN_IF_ERROR(hierro::extract_scene(scene, resources, float(W) / float(H)));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  const auto& camera_frame = scene.registry().ctx().get<hierro::FrameCamera>();
  test::check(draws.items.size() == 2, "extract flattens all visible scene draws");

  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("scene").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene_mesh.spv"));
  pass.on_execute([&draws, &camera_frame](hierro::RenderContext& ctx) -> hierro::Status {
    for (const auto& draw : draws.items) {
      SceneUbo ubo { draw.model, camera_frame.view, camera_frame.proj };
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(ScenePush { draw.mesh.verts, draw.mesh.indices, ubo_address, draw.base_color });
      ctx.draw(draw.mesh.index_count);
    }
    return hierro::Ok();
  });

  RETURN_IF_ERROR(renderer->render_frame());
  ASSIGN_OR_RETURN(auto snapshot, renderer->snapshot(color));
  test::check(snapshot.width == W && snapshot.height == H, "scene readback extent");

  const auto pixel = [&snapshot](uint32_t x, uint32_t y, uint32_t channel) {
    return snapshot.pixels[(size_t(y) * snapshot.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 200 && pixel(18, 32, 1) < 50;
  const bool right_green = pixel(46, 32, 1) > 200 && pixel(46, 32, 0) < 50;
  test::check(left_red, "scene draw reaches the left pixel region");
  test::check(right_green, "scene draw reaches the right pixel region");
  return hierro::Ok();
}

hierro::Status run_gltf_import() {
  constexpr uint32_t W = 64, H = 64;
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("hierro_gltf_" + std::to_string(unique));
  std::error_code fs_error;
  if (!std::filesystem::create_directories(directory, fs_error) || fs_error) {
    return hierro::IoError("failed to create the glTF test directory");
  }
  const auto bin_path = directory / "triangle.bin";
  const auto gltf_path = directory / "triangle.gltf";

  const float positions[] = {
    -0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f, 0.f, 0.5f, 0.f,
  };
  const float normals[] = {
    0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
  };
  const uint16_t indices[] = { 0, 1, 2 };
  {
    std::ofstream bin(bin_path, std::ios::binary);
    bin.write(reinterpret_cast<const char*>(positions), sizeof(positions));
    bin.write(reinterpret_cast<const char*>(normals), sizeof(normals));
    bin.write(reinterpret_cast<const char*>(indices), sizeof(indices));
    if (!bin) {
      return hierro::IoError("failed to write the glTF test binary");
    }
  }
  {
    std::ofstream gltf(gltf_path);
    gltf << R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [
    { "name": "parent", "translation": [ 1.0, 0.0, 0.0 ], "children": [ 1 ] },
    { "name": "child", "translation": [ 0.0, 2.0, 0.0 ], "mesh": 0 }
  ],
  "materials": [
    {
      "name": "green",
      "pbrMetallicRoughness": {
        "baseColorFactor": [ 0.2, 0.9, 0.4, 1.0 ],
        "metallicFactor": 0.8,
        "roughnessFactor": 0.2
      }
    }
  ],
  "meshes": [
    {
      "primitives": [
        { "attributes": { "POSITION": 0, "NORMAL": 1 }, "indices": 2, "material": 0 }
      ]
    }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 6 }
  ],
  "buffers": [ { "uri": "triangle.bin", "byteLength": 78 } ]
})";
    if (!gltf) {
      return hierro::IoError("failed to write the glTF test JSON");
    }
  }

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  RETURN_IF_ERROR(app.finish());
  app.world().resource<hierro::Environment>().ibl_intensity = 0.f;

  ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(app.world(), gltf_path));
  const auto second_gltf_path = directory / "triangle_two.gltf";
  std::filesystem::copy_file(gltf_path, second_gltf_path, fs_error);
  if (fs_error) {
    return hierro::IoError("failed to copy the second glTF test file");
  }
  ASSIGN_OR_RETURN(auto second_loaded, hierro::load_gltf(app.world(), second_gltf_path));
  test::check(
    second_loaded.meshes.size() == loaded.meshes.size(),
    "loading two glTF files with empty prefixes avoids name collisions"
  );

  hierro::DirectionalLight light;
  light.direction = { 0.f, 0.f, -1.f };
  light.intensity = 3.f;
  light.cast_shadows = false;
  app.world().spawn(light);
  app.world().spawn(
    hierro::Transform::looking_at({ 1.f, 2.f, 4.f }, { 1.f, 2.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );

  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto& registry = app.world().registry();
  entt::entity parent_entity = entt::null;
  entt::entity child_entity = entt::null;
  registry.view<hierro::Name>().each([&](entt::entity entity, const hierro::Name& name) {
    if (name.value.ends_with("parent")) {
      parent_entity = entity;
    } else if (name.value.ends_with("child")) {
      child_entity = entity;
    }
  });
  test::check(parent_entity != entt::null, "glTF imports the parent node");
  test::check(child_entity != entt::null, "glTF imports the child node");
  test::check(loaded.materials.size() == 1, "glTF imports one PBR material");
  auto& materials = app.world().resource<hierro::Assets<hierro::StandardMaterial>>();
  const hierro::StandardMaterial* material =
    loaded.materials.empty() ? nullptr : materials.get(loaded.materials.front());
  test::check(material != nullptr, "glTF material is registered in Assets");
  if (material) {
    test::check(
      std::abs(material->base_color.r - 0.2f) < 0.001f
        && std::abs(material->base_color.g - 0.9f) < 0.001f
        && std::abs(material->base_color.b - 0.4f) < 0.001f,
      "glTF base color factor is imported"
    );
    test::check(
      std::abs(material->metallic - 0.8f) < 0.001f && std::abs(material->roughness - 0.2f) < 0.001f,
      "glTF metallic and roughness factors are imported"
    );
  }
  test::check(
    child_entity != entt::null && registry.all_of<hierro::WorldTransform>(child_entity),
    "glTF nodes receive WorldTransform"
  );
  if (child_entity != entt::null) {
    const auto& world_transform = registry.get<hierro::WorldTransform>(child_entity);
    const glm::vec3 position = world_transform.matrix[3];
    test::check(
      std::abs(position.x - 1.f) < 0.001f && std::abs(position.y - 2.f) < 0.001f
        && std::abs(position.z) < 0.001f,
      "glTF parent-child transforms compose into the child world position"
    );
  }

  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(color));
  size_t lit_pixels = 0;
  for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
    if (int(snapshot.pixels[i]) + int(snapshot.pixels[i + 1]) + int(snapshot.pixels[i + 2]) > 20) {
      ++lit_pixels;
    }
  }
  test::check(lit_pixels > 10, "glTF mesh renders through ForwardPbrPlugin");

  std::filesystem::remove_all(directory, fs_error);
  return hierro::Ok();
}

void append_u32(std::vector<uint8_t>& bytes, uint32_t value) {
  bytes.push_back(static_cast<uint8_t>(value & 0xffu));
  bytes.push_back(static_cast<uint8_t>((value >> 8) & 0xffu));
  bytes.push_back(static_cast<uint8_t>((value >> 16) & 0xffu));
  bytes.push_back(static_cast<uint8_t>((value >> 24) & 0xffu));
}

hierro::Status run_glb_embedded_textures() {
  // A valid 1x1 RGBA PNG stored inside the GLB's BIN chunk.
  const uint8_t png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48,
    0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
    0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78,
    0xda, 0x63, 0x50, 0x78, 0x96, 0xf6, 0x1f, 0x00, 0x05, 0x02, 0x02, 0x6c, 0x71, 0x7b,
    0x42, 0x54, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
  };
  const std::string json = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "name": "glb_node", "mesh": 0 } ],
  "materials": [
    {
      "pbrMetallicRoughness": {
        "baseColorFactor": [ 1.0, 1.0, 1.0, 1.0 ],
        "metallicFactor": 0.8,
        "roughnessFactor": 0.2,
        "baseColorTexture": { "index": 0 },
        "metallicRoughnessTexture": { "index": 0 }
      },
      "normalTexture": { "index": 0, "scale": 0.5 }
    }
  ],
  "textures": [ { "source": 0 } ],
  "images": [ { "bufferView": 3, "mimeType": "image/png" } ],
  "meshes": [
    { "primitives": [
      { "attributes": { "POSITION": 0, "NORMAL": 1 }, "indices": 2, "material": 0 }
    ] }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 6 },
    { "buffer": 0, "byteOffset": 80, "byteLength": 70 }
  ],
  "buffers": [ { "byteLength": 152 } ]
})";

  const float positions[] = {
    -0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f, 0.f, 0.5f, 0.f,
  };
  const float normals[] = {
    0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f,
  };
  const uint16_t indices[] = { 0, 1, 2 };
  std::vector<uint8_t> bin;
  bin.reserve(152);
  for (float value : positions) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    append_u32(bin, bits);
  }
  for (float value : normals) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    append_u32(bin, bits);
  }
  for (uint16_t index : indices) {
    bin.push_back(static_cast<uint8_t>(index & 0xffu));
    bin.push_back(static_cast<uint8_t>(index >> 8));
  }
  bin.resize(80, 0);
  bin.insert(bin.end(), std::begin(png), std::end(png));
  bin.resize(152, 0);

  std::vector<uint8_t> json_chunk(json.begin(), json.end());
  while (json_chunk.size() % 4 != 0) {
    json_chunk.push_back(static_cast<uint8_t>(' '));
  }
  while (bin.size() % 4 != 0) {
    bin.push_back(0);
  }
  std::vector<uint8_t> glb;
  append_u32(glb, 0x46546c67);
  append_u32(glb, 2);
  append_u32(glb, static_cast<uint32_t>(12 + 8 + json_chunk.size() + 8 + bin.size()));
  append_u32(glb, static_cast<uint32_t>(json_chunk.size()));
  append_u32(glb, 0x4e4f534a);
  glb.insert(glb.end(), json_chunk.begin(), json_chunk.end());
  append_u32(glb, static_cast<uint32_t>(bin.size()));
  append_u32(glb, 0x004e4942);
  glb.insert(glb.end(), bin.begin(), bin.end());

  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("hierro_glb_" + std::to_string(unique));
  std::error_code fs_error;
  if (!std::filesystem::create_directories(directory, fs_error) || fs_error) {
    return hierro::IoError("failed to create the GLB test directory");
  }
  const auto glb_path = directory / "embedded.glb";
  {
    std::ofstream file(glb_path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
    if (!file) {
      return hierro::IoError("failed to write the GLB test file");
    }
  }

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  RETURN_IF_ERROR(app.finish());
  ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(app.world(), glb_path));
  test::check(loaded.materials.size() == 1, "GLB imports its material");
  test::check(loaded.textures.size() == 2, "GLB decodes embedded images per color space");
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto& materials = app.world().resource<hierro::Assets<hierro::StandardMaterial>>();
  const hierro::StandardMaterial* material =
    loaded.materials.empty() ? nullptr : materials.get(loaded.materials.front());
  test::check(material != nullptr, "GLB material is registered");
  if (material && render) {
    auto* albedo = render->resources().get(material->albedo_texture);
    auto* metallic_roughness = render->resources().get(material->metallic_roughness_texture);
    test::check(albedo != nullptr, "GLB base color texture is uploaded");
    test::check(metallic_roughness != nullptr, "GLB metallic-roughness texture is uploaded");
    test::check(
      albedo != nullptr && albedo->info().format == hierro::Format::eR8G8B8A8Srgb,
      "GLB base color texture uses sRGB"
    );
    test::check(
      metallic_roughness != nullptr
        && metallic_roughness->info().format == hierro::Format::eR8G8B8A8Unorm,
      "GLB metallic-roughness texture uses linear UNORM"
    );
    test::check(
      material->normal_texture.valid() && std::abs(material->normal_scale - 0.5f) < 0.001f,
      "GLB normal texture and scale are imported"
    );
    auto* normal = render->resources().get(material->normal_texture);
    test::check(
      normal != nullptr && normal->info().format == hierro::Format::eR8G8B8A8Unorm,
      "GLB normal texture uses linear UNORM"
    );
  }
  test::check(!loaded.meshes.empty(), "GLB imports its mesh");

  std::filesystem::remove_all(directory, fs_error);
  return hierro::Ok();
}

hierro::Status setup_ibl_metal(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("IBL test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(
    auto sphere,
    render->resources().add_mesh("ibl_sphere", hierro::MeshData::sphere())
  );
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial metal;
  metal.base_color = { 1.f, 1.f, 1.f, 1.f };
  metal.metallic = 1.f;
  metal.roughness = 0.1f;
  world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { sphere, {}, {}, true, materials.add(metal) }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.ibl_intensity = 1.f;
  environment.draw_skybox = false;
  hierro::DirectionalLight light;
  light.intensity = 0.f;
  light.cast_shadows = false;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status run_ibl_metal() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_ibl_metal);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(color));
  const size_t center = (size_t(32) * snapshot.width + 32) * 4;
  const int luma = int(snapshot.pixels[center]) + int(snapshot.pixels[center + 1])
    + int(snapshot.pixels[center + 2]);
  test::check(luma > 30, "metallic sphere reflects the procedural sky IBL");
  return hierro::Ok();
}

hierro::Status setup_point_light_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("point light test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(
    auto sphere,
    render->resources().add_mesh("point_sphere", hierro::MeshData::sphere())
  );
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.base_color = { 0.8f, 0.8f, 0.8f, 1.f };
  material.roughness = 0.55f;
  world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { sphere, {}, {}, true, materials.add(material) }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.ibl_intensity = 0.f;
  environment.draw_skybox = false;
  hierro::DirectionalLight light;
  light.intensity = 0.f;
  light.cast_shadows = false;
  world.spawn(light);
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 1.2f } },
    hierro::PointLight { .color = { 1.f, 0.04f, 0.01f }, .intensity = 15.f, .range = 8.f }
  );
  return hierro::Ok();
}

hierro::Status run_point_light() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_system(hierro::Stage::Startup, setup_point_light_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  ASSIGN_OR_RETURN(auto lit, render->get_renderer().snapshot(color));
  app.world().registry().view<hierro::PointLight>().each([](hierro::PointLight& light) {
    light.intensity = 0.f;
  });
  RETURN_IF_ERROR(app.update());
  ASSIGN_OR_RETURN(auto dark, render->get_renderer().snapshot(color));

  const size_t center = (size_t(32) * lit.width + 32) * 4;
  const int lit_r = int(lit.pixels[center]);
  const int lit_g = int(lit.pixels[center + 1]);
  const int lit_b = int(lit.pixels[center + 2]);
  const int lit_luma = lit_r + lit_g + lit_b;
  const int dark_luma =
    int(dark.pixels[center]) + int(dark.pixels[center + 1]) + int(dark.pixels[center + 2]);
  test::check(lit_r > lit_g + 20 && lit_r > lit_b + 20, "point light tints the mesh red");
  test::check(lit_luma > dark_luma + 20, "point light brightens the mesh");
  return hierro::Ok();
}

hierro::Status setup_skybox_scene(hierro::World& world) {
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  auto& environment = world.resource<hierro::Environment>();
  environment.draw_skybox = true;
  return hierro::Ok();
}

hierro::Status run_skybox() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color, false, true);
  app.add_system(hierro::Stage::Startup, setup_skybox_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();

  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(color));
  const auto sample = [&snapshot](uint32_t x, uint32_t y) {
    const size_t index = (size_t(y) * snapshot.width + x) * 4;
    return int(snapshot.pixels[index]) + int(snapshot.pixels[index + 1])
      + int(snapshot.pixels[index + 2]);
  };
  const int top = sample(32, 4);
  const int bottom = sample(32, H - 5);
  test::check(top > 15, "skybox renders a non-black sky");
  test::check(std::abs(top - bottom) > 10, "skybox renders a vertical sky gradient");
  return hierro::Ok();
}

hierro::Status run_default_plugins_headless() {
  hierro::App app;
  hierro::DefaultPluginsConfig config;
  config.windowed = false;
  config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  app.add_plugin<hierro::DefaultPlugins>(config);
  RETURN_IF_ERROR(app.finish());
  test::check(
    !app.world().has_resource<hierro::Window>(),
    "headless DefaultPlugins omits WindowPlugin"
  );
  test::check(app.has_plugin<hierro::TimePlugin>(), "DefaultPlugins group expands TimePlugin");
  test::check(app.has_plugin<hierro::ScenePlugin>(), "DefaultPlugins group expands ScenePlugin");
  test::check(
    app.has_plugin<hierro::CascadedShadowPlugin>(),
    "DefaultPlugins group expands CascadedShadowPlugin"
  );
  test::check(
    app.has_plugin<hierro::FrustumCullingPlugin>(),
    "DefaultPlugins group expands FrustumCullingPlugin"
  );
  test::check(
    app.has_plugin<hierro::OcclusionCullingPlugin>(),
    "DefaultPlugins group expands OcclusionCullingPlugin"
  );
  test::check(
    app.has_plugin<hierro::ForwardPbrPlugin>(),
    "DefaultPlugins group expands ForwardPbrPlugin"
  );
  test::check(app.has_plugin<hierro::SkyboxPlugin>(), "DefaultPlugins group expands SkyboxPlugin");
  test::check(
    app.has_plugin<hierro::PostProcessPlugin>(),
    "DefaultPlugins group expands PostProcessPlugin"
  );
  test::check(
    !app.has_plugin<hierro::SsrtPlugin>(),
    "DefaultPlugins leaves SSRT disabled by default"
  );
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(
    render != nullptr && render->get_renderer().is_headless(),
    "headless DefaultPlugins installs a headless renderer"
  );

  hierro::App ssrt_app;
  hierro::DefaultPluginsConfig ssrt_config;
  ssrt_config.windowed = false;
  ssrt_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  ssrt_config.renderer = hierro::MainRendererMode::Deferred;
  ssrt_config.enable_ssrt = true;
  ssrt_app.add_plugin<hierro::DefaultPlugins>(ssrt_config);
  RETURN_IF_ERROR(ssrt_app.finish());
  test::check(
    ssrt_app.has_plugin<hierro::SsrtPlugin>(),
    "DefaultPlugins registers SSRT with deferred rendering and post-processing"
  );

  hierro::App msaa_app;
  hierro::DefaultPluginsConfig msaa_config;
  msaa_config.windowed = false;
  msaa_config.render = hierro::RenderConfig { 16, 16, hierro::Format::eR8G8B8A8Unorm };
  msaa_config.aa = hierro::AntiAliasingMode::Msaa4x;
  msaa_config.enable_ssrt = true;
  msaa_app.add_plugin<hierro::DefaultPlugins>(msaa_config);
  RETURN_IF_ERROR(msaa_app.finish());
  test::check(!msaa_app.has_plugin<hierro::SsrtPlugin>(), "DefaultPlugins disables SSRT with MSAA");
  return hierro::Ok();
}

hierro::Status run_shadow_texel_snapping() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::Scene scene;
  const auto camera = scene.create_entity("camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 0.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = scene.create_entity("light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 6.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);

  RETURN_IF_ERROR(hierro::extract_scene(scene, renderer->resources(), 1.f));
  const auto& first_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto& frame_lights = scene.registry().ctx().get<hierro::FrameLights>();
  const hierro::CascadedShadowSettings settings;
  const std::array<float, 4> resolutions { 2048.f, 2048.f, 2048.f, 2048.f };
  const auto first =
    hierro::compute_shadow_cascades(first_camera, frame_lights, settings, resolutions);
  scene.registry().get<hierro::Transform>(camera).position.x += 0.0001f;
  RETURN_IF_ERROR(hierro::extract_scene(scene, renderer->resources(), 1.f));
  const auto& second_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto second = hierro::compute_shadow_cascades(
    second_camera,
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    resolutions
  );
  test::check(
    matrix_near(first.view_proj[0], second.view_proj[0]),
    "sub-texel camera motion leaves the shadow light matrix snapped"
  );
  return hierro::Ok();
}

hierro::Status run_scene_render_plugin_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  // Deliberately register the render stack in reverse dependency order.
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  RETURN_IF_ERROR(app.finish());
  test::check(app.has_plugin<hierro::CascadedShadowPlugin>(), "cascaded shadow plugin is built");
  test::check(app.has_plugin<hierro::ForwardPbrPlugin>(), "forward plugin is built");
  test::check(app.has_plugin<hierro::SkyboxPlugin>(), "skybox plugin is built");
  test::check(app.has_plugin<hierro::PostProcessPlugin>(), "post process plugin is built");
  return hierro::Ok();
}

hierro::Status run_post_process_hdr() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("post-process test requires RenderPlugin");
    }
    auto& graph = render->graph();
    (void)graph.add_color_target(hierro::Format::eR16G16B16A16F);
    (void)graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = hierro::ImageId { 1 };
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 2 };
  post.enable_bloom = true;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "post-process test has RenderDevice");
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(hierro::ImageId { 2 }));
  test::check(snapshot.width == W && snapshot.height == H, "post-process output extent");
  bool non_black = false;
  for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
    if (snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0 || snapshot.pixels[i + 2] != 0) {
      non_black = true;
      break;
    }
  }
  test::check(non_black, "post-process HDR output is not black");
  return hierro::Ok();
}

hierro::Status run_invalid_default_plugins_modes() {
  hierro::DefaultPluginsConfig deferred_msaa;
  deferred_msaa.renderer = hierro::MainRendererMode::Deferred;
  deferred_msaa.aa = hierro::AntiAliasingMode::Msaa4x;
  hierro::App deferred_app;
  deferred_app.add_plugin<hierro::DefaultPlugins>(deferred_msaa);
  auto deferred = deferred_app.finish();
  test::check(
    !deferred && deferred.error().code == hierro::Code::InvalidArgument,
    "deferred renderer rejects MSAA"
  );

  hierro::DefaultPluginsConfig taa_without_post;
  taa_without_post.aa = hierro::AntiAliasingMode::Taa;
  taa_without_post.enable_post_process = false;
  hierro::App taa_app;
  taa_app.add_plugin<hierro::DefaultPlugins>(taa_without_post);
  auto taa = taa_app.finish();
  test::check(
    !taa && taa.error().code == hierro::Code::InvalidArgument,
    "TAA requires the post-processing HDR pipeline"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_taa_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::TaaPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  RETURN_IF_ERROR(app.finish());
  test::check(
    app.has_plugin<hierro::CascadedShadowPlugin>(),
    "deferred cascaded shadow plugin is built"
  );
  test::check(app.has_plugin<hierro::DeferredPbrPlugin>(), "deferred plugin is built");
  test::check(app.has_plugin<hierro::TaaPlugin>(), "TAA plugin is built");
  test::check(app.has_plugin<hierro::PostProcessPlugin>(), "post process plugin is built");
  return hierro::Ok();
}

hierro::Status run_taa_jitter() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::TaaPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }),
      hierro::Camera {}
    );
    return hierro::Ok();
  });
  RETURN_IF_ERROR(app.update());

  const auto& first_camera = app.world().resource<hierro::FrameCamera>();
  const auto& first_temporal = app.world().resource<hierro::FrameTemporalCamera>();
  const glm::vec2 first_jitter = first_temporal.jitter_ndc;
  const glm::mat4 first_view_proj = first_camera.view_proj_unjittered;
  test::check(glm::length(first_jitter) > 0.f, "TAA jitter is non-zero");
  test::check(
    !matrix_near(first_camera.proj, first_camera.proj_unjittered),
    "TAA jitter modifies only the jittered projection"
  );

  RETURN_IF_ERROR(app.update());
  const auto& second_temporal = app.world().resource<hierro::FrameTemporalCamera>();
  test::check(first_jitter != second_temporal.jitter_ndc, "TAA jitter changes between frames");
  test::check(
    matrix_near(first_view_proj, second_temporal.prev_view_proj_unjittered),
    "TAA retains the previous unjittered matrix"
  );
  return hierro::Ok();
}

hierro::Status run_main_renderer_slot_conflict() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  auto status = app.finish();
  test::check(
    !status && status.error().code == hierro::Code::InvalidArgument,
    "forward and deferred main renderers share a mutually exclusive slot"
  );
  return hierro::Ok();
}

hierro::Status run_deferred_pbr() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("deferred test requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig config;
  config.target = hierro::ImageId { 1 };
  config.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(config);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "deferred test has RenderDevice");
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(hierro::ImageId { 1 }));
  bool non_black = false;
  for (size_t i = 0; i + 2 < snapshot.pixels.size(); i += 4) {
    if (snapshot.pixels[i] != 0 || snapshot.pixels[i + 1] != 0 || snapshot.pixels[i + 2] != 0) {
      non_black = true;
      break;
    }
  }
  test::check(non_black, "deferred PBR renders a non-black image");
  return hierro::Ok();
}

hierro::Status run_cascaded_shadow_splits() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::Scene scene;
  const auto camera = scene.create_entity("camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 5.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = scene.create_entity("light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 20.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);
  hierro::CascadedShadowSettings settings;
  settings.cascade_count = 4;
  settings.max_distance = 20.f;
  RETURN_IF_ERROR(hierro::extract_scene(scene, renderer->resources(), 1.f));
  const std::array<float, 4> resolutions { 2048.f, 2048.f, 2048.f, 2048.f };
  const auto data = hierro::compute_shadow_cascades(
    scene.registry().ctx().get<hierro::FrameCamera>(),
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    resolutions
  );
  test::check(data.count == 4, "cascaded shadows expose four layers");
  bool increasing = true;
  for (uint32_t i = 1; i < data.count; ++i) {
    increasing = increasing && data.split_depths[i] > data.split_depths[i - 1];
  }
  test::check(increasing, "cascade split depths increase monotonically");
  return hierro::Ok();
}

struct FrustumSceneState {
  entt::entity front = entt::null;
};

hierro::Status setup_frustum_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("frustum test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(
    auto mesh,
    render->resources().add_mesh("frustum_cube", hierro::MeshData::cube())
  );
  auto& state = world.insert_resource<FrustumSceneState>();
  state.front = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -2.f } },
    hierro::MeshRenderer { mesh, {}, {}, true, {} }
  );
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 8.f } },
    hierro::MeshRenderer { mesh, {}, {}, true, {} }
  );
  world.spawn(
    hierro::Transform { .position = { 20.f, 0.f, 0.f } },
    hierro::MeshRenderer { mesh, {}, {}, true, {} }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  return hierro::Ok();
}

hierro::Status run_frustum_culling() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_frustum_scene);
  RETURN_IF_ERROR(app.update());

  const auto& draws = app.world().resource<hierro::FrameDraws>();
  const auto& visible_draws = app.world().resource<hierro::VisibleDraws>();
  const auto& stats = app.world().resource<hierro::CullingStats>();
  const auto& state = app.world().resource<FrustumSceneState>();
  test::check(draws.items.size() == 3, "frustum culling keeps the full draw list");
  test::check(visible_draws.visible.size() == 1, "frustum culling keeps one visible draw");
  test::check(stats.total_draws == 3, "frustum stats report every draw");
  test::check(stats.frustum_culled == 2, "frustum stats report two culled draws");
  test::check(stats.visible_draws == 1, "frustum stats report one visible draw");
  test::check(
    draws.items[visible_draws.visible[0]].entity_id
      == static_cast<uint32_t>(entt::to_integral(state.front)),
    "frustum culling keeps the draw in front of the camera"
  );
  return hierro::Ok();
}

struct OcclusionSceneState {
  entt::entity plate = entt::null;
  entt::entity hidden = entt::null;
  entt::entity camera = entt::null;
};

hierro::Status setup_occlusion_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("occlusion test requires RenderPlugin");
  }
  auto& resources = render->resources();
  ASSIGN_OR_RETURN(
    auto plate_mesh,
    resources.add_mesh("occlusion_plate", hierro::MeshData::quad())
  );
  ASSIGN_OR_RETURN(
    auto hidden_mesh,
    resources.add_mesh("occlusion_hidden", hierro::MeshData::cube())
  );
  auto& state = world.insert_resource<OcclusionSceneState>();
  state.plate = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 1.f }, .scale = { 20.f, 20.f, 20.f } },
    hierro::MeshRenderer { plate_mesh, {}, {}, true, {} }
  );
  state.hidden = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -2.f } },
    hierro::MeshRenderer { hidden_mesh, {}, {}, true, {} }
  );
  state.camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  return hierro::Ok();
}

hierro::Status run_occlusion_culling() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::FrustumCullingPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::OcclusionCullingConfig occlusion;
  occlusion.max_queries = 8;
  app.add_plugin<hierro::OcclusionCullingPlugin>(occlusion);
  app.add_system(hierro::Stage::Startup, setup_occlusion_scene);
  auto& world = app.world();
  uint64_t last_generation = 0;
  bool monotonic = true;
  for (uint32_t frame = 0; frame < 2; ++frame) {
    RETURN_IF_ERROR(app.update());
    auto* active_render = world.try_resource<hierro::RenderDevice>();
    const uint64_t generation = active_render->get_renderer().occlusion_results().generation;
    monotonic = monotonic && generation >= last_generation;
    last_generation = generation;
  }
  test::check(monotonic, "occlusion results never regress to an older generation");
  test::check(
    world.resource<hierro::CullingStats>().occlusion_culled == 0,
    "a single occluded query frame does not hide a draw"
  );
  for (uint32_t frame = 0; frame < 2; ++frame) {
    RETURN_IF_ERROR(app.update());
    auto* active_render = world.try_resource<hierro::RenderDevice>();
    const uint64_t generation = active_render->get_renderer().occlusion_results().generation;
    monotonic = monotonic && generation >= last_generation;
    last_generation = generation;
  }
  test::check(monotonic, "occlusion result generations stay monotonic after hysteresis");
  auto* render = world.try_resource<hierro::RenderDevice>();
  test::check(
    render && render->get_renderer().occlusion_query_capacity() == 8,
    "occlusion query pools expose their configured capacity"
  );
  const auto& snapshot = render->get_renderer().occlusion_results();
  test::check(
    snapshot.generation != 0 && !snapshot.samples.empty(),
    "occlusion query results publish a completed generation"
  );
  const auto& initial_visible = world.resource<hierro::VisibleDraws>();
  test::check(
    initial_visible.visible.size() == 1 && initial_visible.occlusion_candidates.size() == 2,
    "occluded draws stay in the query candidate list"
  );
  const auto& stats = world.resource<hierro::CullingStats>();
  test::check(stats.occlusion_culled >= 1, "frustum-then-occlusion keeps the second layer's stats");
  test::check(stats.occlusion_culled >= 1, "hardware occlusion culling removes the hidden draw");
  const auto hidden_entity = world.resource<OcclusionSceneState>().hidden;
  world.registry().get<hierro::MeshRenderer>(world.resource<OcclusionSceneState>().plate).visible =
    false;
  for (uint32_t frame = 0; frame < 4; ++frame) {
    RETURN_IF_ERROR(app.update());
  }
  const auto& recovered = world.resource<hierro::CullingStats>();
  test::check(
    recovered.occlusion_culled == 0,
    "occlusion culling recovers after the occluder moves"
  );
  const auto& frame_draws = world.resource<hierro::FrameDraws>();
  const auto& frame_visible = world.resource<hierro::VisibleDraws>();
  bool hidden_visible = false;
  for (const uint32_t index : frame_visible.visible) {
    hidden_visible = hidden_visible
      || (index < frame_draws.items.size()
          && frame_draws.items[index].entity_id
            == static_cast<uint32_t>(entt::to_integral(hidden_entity)));
  }
  test::check(hidden_visible, "the formerly hidden draw returns to the visible list");
  return hierro::Ok();
}

hierro::Status run_stale_occlusion_cleanup() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::FrustumCullingPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::OcclusionCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_occlusion_scene);
  auto& world = app.world();
  for (uint32_t frame = 0; frame < 4; ++frame) {
    RETURN_IF_ERROR(app.update());
  }
  auto& state = world.resource<OcclusionSceneState>();
  test::check(
    world.resource<hierro::CullingStats>().occlusion_culled >= 1,
    "stale-state setup hides the occluded draw"
  );

  world.registry().get<hierro::Transform>(state.camera) =
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 10.f });
  for (uint32_t frame = 0; frame < 3; ++frame) {
    RETURN_IF_ERROR(app.update());
  }
  bool hidden_candidate = false;
  const auto& away_draws = world.resource<hierro::FrameDraws>();
  const auto& away_visible = world.resource<hierro::VisibleDraws>();
  for (const uint32_t index : away_visible.occlusion_candidates) {
    hidden_candidate = hidden_candidate
      || (index < away_draws.items.size()
          && away_draws.items[index].entity_id
            == static_cast<uint32_t>(entt::to_integral(state.hidden)));
  }
  test::check(!hidden_candidate, "looking away evicts the hidden entity from query candidates");

  world.registry().get<hierro::Transform>(state.camera) =
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f });
  RETURN_IF_ERROR(app.update());
  bool hidden_visible = false;
  const auto& frame_draws = world.resource<hierro::FrameDraws>();
  const auto& frame_visible = world.resource<hierro::VisibleDraws>();
  for (const uint32_t index : frame_visible.visible) {
    hidden_visible = hidden_visible
      || (index < frame_draws.items.size()
          && frame_draws.items[index].entity_id
            == static_cast<uint32_t>(entt::to_integral(state.hidden)));
  }
  test::check(hidden_visible, "returning to the frustum does not reuse stale occlusion streaks");
  return hierro::Ok();
}

hierro::Status run_culling_topology() {
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::FrustumCullingPlugin>();
    RETURN_IF_ERROR(app.finish());
    test::check(app.has_plugin<hierro::FrustumCullingPlugin>(), "frustum-only topology builds");
  }
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::OcclusionCullingPlugin>();
    RETURN_IF_ERROR(app.finish());
    test::check(app.has_plugin<hierro::OcclusionCullingPlugin>(), "occlusion-only topology builds");
  }
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    // Deliberately register the second layer before its soft dependency.
    app.add_plugin<hierro::OcclusionCullingPlugin>();
    app.add_plugin<hierro::FrustumCullingPlugin>();
    RETURN_IF_ERROR(app.finish());
    test::check(
      app.has_plugin<hierro::FrustumCullingPlugin>()
        && app.has_plugin<hierro::OcclusionCullingPlugin>(),
      "combined culling topology builds"
    );
    hierro::OcclusionCullingPlugin occlusion;
    const auto dependencies = occlusion.after_plugins();
    test::check(
      std::ranges::contains(dependencies, hierro::plugin_id<hierro::FrustumCullingPlugin>()),
      "occlusion culling orders itself after frustum culling"
    );
  }
  return hierro::Ok();
}

struct WallSelfOcclusionState {
  entt::entity camera = entt::null;
  entt::entity wall = entt::null;
};

hierro::Status setup_wall_self_occlusion_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("wall occlusion test requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(
    auto wall_mesh,
    render->resources().add_mesh("wall_self", hierro::MeshData::cube())
  );
  auto& state = world.insert_resource<WallSelfOcclusionState>();
  state.wall = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 0.f }, .scale = { 6.f, 6.f, 0.4f } },
    hierro::MeshRenderer { wall_mesh, {}, {}, true, {} }
  );
  state.camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  return hierro::Ok();
}

hierro::Status run_wall_self_occlusion() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  hierro::OcclusionCullingConfig occlusion;
  occlusion.max_queries = 4;
  app.add_plugin<hierro::OcclusionCullingPlugin>(occlusion);
  app.add_system(hierro::Stage::Startup, setup_wall_self_occlusion_scene);
  auto& world = app.world();
  bool wall_always_visible = true;
  for (uint32_t frame = 0; frame < 8; ++frame) {
    RETURN_IF_ERROR(app.update());
    auto& camera_transform =
      world.registry().get<hierro::Transform>(world.resource<WallSelfOcclusionState>().camera);
    camera_transform.position.x = (frame & 1u) != 0u ? 0.0002f : -0.0002f;
    camera_transform.position.z = 5.f + ((frame & 2u) != 0u ? 0.0001f : -0.0001f);
    const auto& stats = world.resource<hierro::CullingStats>();
    const auto& draws = world.resource<hierro::FrameDraws>();
    const auto& visible_draws = world.resource<hierro::VisibleDraws>();
    const auto wall_entity = world.resource<WallSelfOcclusionState>().wall;
    bool wall_visible = false;
    for (const uint32_t index : visible_draws.visible) {
      wall_visible = wall_visible
        || (index < draws.items.size()
            && draws.items[index].entity_id
              == static_cast<uint32_t>(entt::to_integral(wall_entity)));
    }
    wall_always_visible = wall_always_visible && stats.occlusion_culled == 0 && wall_visible;
  }
  test::check(wall_always_visible, "coplanar wall proxy stays visible with hardware depth bias");
  return hierro::Ok();
}

hierro::Status run_decoupled_extract() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }),
      hierro::Camera {}
    );
    return hierro::Ok();
  });
  RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  test::check(world.has_resource<hierro::FrameCamera>(), "core extract publishes FrameCamera");
  test::check(world.has_resource<hierro::FrameLights>(), "core extract publishes FrameLights");
  test::check(world.has_resource<hierro::FrameDraws>(), "core extract publishes FrameDraws");
  test::check(world.has_resource<hierro::VisibleDraws>(), "core extract publishes VisibleDraws");
  test::check(
    !world.has_resource<hierro::FrameShadowCascades>(),
    "core extract does not publish shadow cascades"
  );
  test::check(
    !world.has_resource<hierro::FrameTemporalCamera>(),
    "core extract does not publish TAA temporal state"
  );
  const auto& camera = world.resource<hierro::FrameCamera>();
  test::check(camera.valid, "core extract marks the camera valid");
  test::check(
    matrix_near(camera.proj, camera.proj_unjittered),
    "core extract leaves the projection unjittered"
  );
  return hierro::Ok();
}

hierro::Status run_alpha_cutoff_extract() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  hierro::Scene scene;
  auto& resources = renderer->resources();
  ASSIGN_OR_RETURN(auto mesh, resources.add_mesh("alpha_cutoff_mesh", make_triangle()));
  auto& materials = scene.registry().ctx().emplace<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.alpha_cutoff = 0.35f;
  const auto material_handle = materials.add(material);
  const auto camera = scene.create_entity("camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  const auto entity = scene.create_entity("masked");
  scene.registry().emplace<hierro::MeshRenderer>(
    entity,
    hierro::MeshRenderer { mesh, {}, {}, true, material_handle }
  );
  RETURN_IF_ERROR(hierro::extract_scene(scene, resources, 1.f));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  test::check(
    draws.items.size() == 1 && draws.items.front().alpha_cutoff == 0.35f,
    "extract copies StandardMaterial alpha cutoff into the draw"
  );
  return hierro::Ok();
}

hierro::Status run_shadow_resolution_split() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::Scene scene;
  const auto camera = scene.create_entity("camera");
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 3.f, 5.f };
  scene.registry().emplace<hierro::Camera>(camera);
  const auto light = scene.create_entity("light");
  hierro::DirectionalLight directional;
  directional.direction = { -0.4f, -1.f, -0.2f };
  directional.shadow_max_distance = 20.f;
  scene.registry().emplace<hierro::DirectionalLight>(light, directional);
  hierro::CascadedShadowSettings settings;
  settings.cascade_count = 4;
  settings.max_distance = 20.f;
  RETURN_IF_ERROR(hierro::extract_scene(scene, renderer->resources(), 1.f));
  const auto& frame_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto& frame_lights = scene.registry().ctx().get<hierro::FrameLights>();
  const std::array<float, 4> full { 2048.f, 2048.f, 2048.f, 2048.f };
  const std::array<float, 4> varied { 2048.f, 1024.f, 1024.f, 1024.f };
  const auto baseline = hierro::compute_shadow_cascades(frame_camera, frame_lights, settings, full);
  const auto downscaled =
    hierro::compute_shadow_cascades(frame_camera, frame_lights, settings, varied);
  bool texel_ratio = downscaled.count == 4;
  for (uint32_t i = 0; i < downscaled.count; ++i) {
    const float expected = baseline.world_texel[i] * (full[i] / varied[i]);
    texel_ratio = texel_ratio && std::abs(downscaled.world_texel[i] - expected) < 1e-4f;
  }
  test::check(texel_ratio, "per-cascade shadow resolutions scale world texels");

  const auto first = downscaled.view_proj[1];
  scene.registry().get<hierro::Transform>(camera).position.x += 0.0001f;
  RETURN_IF_ERROR(hierro::extract_scene(scene, renderer->resources(), 1.f));
  const auto second = hierro::compute_shadow_cascades(
    scene.registry().ctx().get<hierro::FrameCamera>(),
    scene.registry().ctx().get<hierro::FrameLights>(),
    settings,
    varied
  );
  test::check(
    matrix_near(first, second.view_proj[1]),
    "per-cascade texel snapping survives sub-texel camera motion"
  );
  return hierro::Ok();
}

hierro::Status run_ssrt_topology() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::PostProcessPlugin>();
  app.add_plugin<hierro::TaaPlugin>();
  app.add_plugin<hierro::SsrtPlugin>();
  app.add_plugin<hierro::SkyboxPlugin>();
  app.add_plugin<hierro::DeferredPbrPlugin>();
  app.add_plugin<hierro::CascadedShadowPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  RETURN_IF_ERROR(app.finish());
  test::check(app.has_plugin<hierro::SsrtPlugin>(), "SSRT topology builds");
  test::check(app.has_plugin<hierro::TaaPlugin>(), "TAA topology builds with SSRT");
  test::check(
    app.has_plugin<hierro::PostProcessPlugin>(),
    "post-process topology builds with SSRT"
  );

  hierro::CascadedShadowPlugin shadow;
  hierro::DeferredPbrPlugin deferred;
  hierro::SkyboxPlugin skybox;
  hierro::SsrtPlugin ssrt;
  hierro::TaaPlugin taa;
  hierro::PostProcessPlugin post;
  const auto deferred_after = deferred.after_slots();
  const auto skybox_after = skybox.after_slots();
  const auto ssrt_after = ssrt.after_slots();
  const auto taa_after = taa.after_slots();
  const auto post_after = post.after_slots();
  test::check(
    shadow.slot() == std::optional<std::string_view>("shadow_provider")
      && std::ranges::contains(deferred_after, std::string_view("shadow_provider")),
    "deferred renderer orders after cascaded shadows"
  );
  test::check(
    std::ranges::contains(skybox_after, std::string_view("main_renderer")),
    "skybox orders after the main renderer"
  );
  test::check(
    std::ranges::contains(ssrt_after, std::string_view("main_renderer"))
      && std::ranges::contains(ssrt_after, std::string_view("skybox")),
    "SSRT orders after the main renderer and skybox"
  );
  test::check(std::ranges::contains(taa_after, std::string_view("ssrt")), "TAA orders after SSRT");
  test::check(
    std::ranges::contains(post_after, std::string_view("ssrt")),
    "post-process orders after SSRT"
  );
  return hierro::Ok();
}

hierro::Status run_ssrt_headless() {
  constexpr uint32_t W = 32, H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("SSRT test requires RenderPlugin");
    }
    const auto target = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    render->graph().export_image(target);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = hierro::ImageId { 1 };
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::SsrtPlugin>();
  hierro::PostProcessConfig post;
  post.input_color_name = "scene.main_color";
  post.output_target = hierro::ImageId { 1 };
  post.enable_bloom = false;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  for (uint32_t frame = 0; frame < 3; ++frame) {
    RETURN_IF_ERROR(app.update());
  }
  test::check(true, "SSRT deferred pipeline runs for three frames");
  return hierro::Ok();
}

hierro::Status run_raytrace_software() {
  constexpr uint32_t W = 32, H = 32;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("raytrace test requires RenderPlugin");
    }
    const auto target = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    render->graph().export_image(target);
    return hierro::Ok();
  });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    world.ensure_resource<hierro::RayTraceSettings>().requested_backend =
      hierro::RayTraceBackend::Software;
    return hierro::Ok();
  });
  app.add_plugin<hierro::RayTracingScenePlugin>();
  app.add_plugin<hierro::RayTracePbrPlugin>();
  hierro::PostProcessConfig post;
  post.output_target = hierro::ImageId { 1 };
  post.enable_bloom = false;
  app.add_plugin<hierro::PostProcessPlugin>(post);
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("raytrace test requires RenderPlugin");
    }
    ASSIGN_OR_RETURN(
      auto mesh,
      render->resources().add_mesh("raytrace_test_cube", hierro::MeshData::cube())
    );
    auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
    hierro::StandardMaterial material;
    material.base_color = { 1.f, 0.7f, 0.2f, 1.f };
    material.roughness = 0.3f;
    material.emissive = { 4.f, 2.5f, 0.5f };
    world.spawn(
      hierro::Transform { .position = { 0.f, 0.f, 0.f } },
      hierro::MeshRenderer { mesh, {}, {}, true, materials.add(material) }
    );
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 3.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    world.spawn(
      hierro::DirectionalLight {
        .direction = { 0.f, -1.f, -0.4f },
        .color = { 1.f, 0.95f, 0.85f },
        .intensity = 3.f,
      }
    );
    return hierro::Ok();
  });
  for (uint32_t frame = 0; frame < 2; ++frame) {
    RETURN_IF_ERROR(app.update());
  }
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("raytrace test lost RenderDevice");
  }
  ASSIGN_OR_RETURN(auto snapshot, render->get_renderer().snapshot(hierro::ImageId { 1 }));
  const size_t center = (size_t(H / 2) * snapshot.width + W / 2) * 4;
  const int r = snapshot.pixels[center];
  const int g = snapshot.pixels[center + 1];
  const int b = snapshot.pixels[center + 2];
  test::check(r + g + b > 20, "software BVH path trace produces a lit center pixel");
  test::check(
    std::isfinite(float(r)) && std::isfinite(float(g)) && std::isfinite(float(b)),
    "software BVH path trace produces finite pixels"
  );
  return hierro::Ok();
}

hierro::Status run_raytrace_slot_conflict() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::RayTracingScenePlugin>();
  app.add_plugin<hierro::ForwardPbrPlugin>();
  app.add_plugin<hierro::RayTracePbrPlugin>();
  auto result = app.finish();
  test::check(
    !result && result.error().code == hierro::Code::InvalidArgument,
    "RayTracePbrPlugin and ForwardPbrPlugin conflict on main_renderer"
  );
  return hierro::Ok();
}

hierro::Status run_default_plugins_raytrace() {
  hierro::App app;
  hierro::DefaultPluginsConfig config;
  config.windowed = false;
  config.render = hierro::RenderConfig { 8, 8 };
  config.renderer = hierro::MainRendererMode::RayTrace;
  config.rt_backend = hierro::RayTraceBackend::Software;
  app.add_plugin<hierro::DefaultPlugins>(config);
  RETURN_IF_ERROR(app.finish());
  test::check(
    app.has_plugin<hierro::RayTracingScenePlugin>(),
    "DefaultPlugins expands RayTracingScenePlugin"
  );
  test::check(
    app.has_plugin<hierro::RayTracePbrPlugin>(),
    "DefaultPlugins expands RayTracePbrPlugin"
  );
  test::check(
    !app.has_plugin<hierro::CascadedShadowPlugin>() && !app.has_plugin<hierro::SkyboxPlugin>()
      && !app.has_plugin<hierro::SsrtPlugin>() && !app.has_plugin<hierro::TaaPlugin>()
      && !app.has_plugin<hierro::FrustumCullingPlugin>()
      && !app.has_plugin<hierro::OcclusionCullingPlugin>(),
    "DefaultPlugins skips raster-only plugins for the ray-tracing renderer"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_default_plugins_headless());
  EXIT_IF_ERROR(run_decoupled_extract());
  EXIT_IF_ERROR(run_shadow_texel_snapping());
  EXIT_IF_ERROR(run_scene_render_plugin_topology());
  EXIT_IF_ERROR(run_post_process_hdr());
  EXIT_IF_ERROR(run_main_renderer_slot_conflict());
  EXIT_IF_ERROR(run_invalid_default_plugins_modes());
  EXIT_IF_ERROR(run_deferred_taa_topology());
  EXIT_IF_ERROR(run_ssrt_topology());
  EXIT_IF_ERROR(run_ssrt_headless());
  EXIT_IF_ERROR(run_raytrace_software());
  EXIT_IF_ERROR(run_raytrace_slot_conflict());
  EXIT_IF_ERROR(run_default_plugins_raytrace());
  EXIT_IF_ERROR(run_deferred_pbr());
  EXIT_IF_ERROR(run_cascaded_shadow_splits());
  EXIT_IF_ERROR(run_shadow_resolution_split());
  EXIT_IF_ERROR(run_frustum_culling());
  EXIT_IF_ERROR(run_occlusion_culling());
  EXIT_IF_ERROR(run_wall_self_occlusion());
  EXIT_IF_ERROR(run_stale_occlusion_cleanup());
  EXIT_IF_ERROR(run_culling_topology());
  EXIT_IF_ERROR(run_taa_jitter());
  EXIT_IF_ERROR(run_hierarchy_and_cycle());
  EXIT_IF_ERROR(run_plugin_integration());
  EXIT_IF_ERROR(run_assets());
  EXIT_IF_ERROR(run_gltf_import());
  EXIT_IF_ERROR(run_glb_embedded_textures());
  EXIT_IF_ERROR(run_ibl_metal());
  EXIT_IF_ERROR(run_point_light());
  EXIT_IF_ERROR(run_skybox());
  EXIT_IF_ERROR(run_pbr_materials());
  EXIT_IF_ERROR(run_shadow_map());
  EXIT_IF_ERROR(run_forward_pbr_plugin());
  EXIT_IF_ERROR(run_fly_camera());
  EXIT_IF_ERROR(run_transform_plugin());
  EXIT_IF_ERROR(run_extract_filtering());
  EXIT_IF_ERROR(run_alpha_cutoff_extract());
  EXIT_IF_ERROR(run_end_to_end());
  return test::report();
}
