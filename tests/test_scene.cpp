#include "hierro/core.hpp"
#include "hierro/hierro.hpp"
#include "hierro/scene.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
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
    const auto& frame_data = world_ptr->resource<hierro::FrameSceneData>();
    for (const auto& draw : frame_data.draws) {
      SceneUbo ubo { draw.model, frame_data.view, frame_data.proj };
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
  app.add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::offscreen(W, H));
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto color = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
  hierro::MeshRenderConfig config;
  config.target = color;
  config.enable_shadows = false;
  config.clear_color = { 0.f, 0.f, 0.f, 1.f };
  app.add_plugin<hierro::MeshRenderPlugin>(config);
  app.add_system(hierro::Stage::Startup, setup_pbr_scene);
  RETURN_IF_ERROR(app.update());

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
  light.shadow_extent = 6.f;
  world.spawn(light);
  return hierro::Ok();
}

hierro::Status run_shadow_map() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::offscreen(W, H));
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto color = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
  hierro::MeshRenderConfig config;
  config.target = color;
  config.enable_shadows = true;
  config.shadow_map_size = 512;
  config.clear_color = { 0.f, 0.f, 0.f, 1.f };
  app.add_plugin<hierro::MeshRenderPlugin>(config);
  app.add_system(hierro::Stage::Startup, setup_shadow_scene);
  RETURN_IF_ERROR(app.update());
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
  test::check(lit_pixels > 10, "shadow test has a lit ground region");
  test::check(max_drop > 20, "shadow map darkens the occluded ground region");
  return hierro::Ok();
}

hierro::Status run_mesh_render_plugin() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::offscreen(W, H));

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  test::check(render != nullptr, "MeshRenderPlugin test has RenderDevice");
  auto color = render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
  hierro::MeshRenderConfig config;
  config.target = color;
  app.add_plugin<hierro::MeshRenderPlugin>(config);
  app.add_system(hierro::Stage::Startup, setup_mesh_plugin_scene);
  RETURN_IF_ERROR(app.update());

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
  test::check(left_red, "MeshRenderPlugin renders the left scene draw");
  test::check(right_green, "MeshRenderPlugin renders the right scene draw");
  return hierro::Ok();
}

hierro::Status run_plugin_integration() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::offscreen(W, H));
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
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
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

  ASSIGN_OR_RETURN(auto data, hierro::extract_scene(scene, resources, 1.f));
  test::check(data.draws.size() == 1, "extract skips hidden and stale mesh entities");
  test::check(
    !data.draws.empty() && data.draws.front().mesh.index_count == 3,
    "extract resolves a MeshAddress for visible entities"
  );
  return hierro::Ok();
}

hierro::Status run_end_to_end() {
  constexpr uint32_t W = 64, H = 64;
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(W, H)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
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

  ASSIGN_OR_RETURN(auto data, hierro::extract_scene(scene, resources, float(W) / float(H)));
  test::check(data.draws.size() == 2, "extract flattens all visible scene draws");

  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("scene").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene_mesh.spv"));
  pass.on_execute([&data](hierro::RenderContext& ctx) -> hierro::Status {
    for (const auto& draw : data.draws) {
      SceneUbo ubo { draw.model, data.view, data.proj };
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

} // namespace

int main() {
  EXIT_IF_ERROR(run_hierarchy_and_cycle());
  EXIT_IF_ERROR(run_plugin_integration());
  EXIT_IF_ERROR(run_assets());
  EXIT_IF_ERROR(run_pbr_materials());
  EXIT_IF_ERROR(run_shadow_map());
  EXIT_IF_ERROR(run_mesh_render_plugin());
  EXIT_IF_ERROR(run_fly_camera());
  EXIT_IF_ERROR(run_transform_plugin());
  EXIT_IF_ERROR(run_extract_filtering());
  EXIT_IF_ERROR(run_end_to_end());
  return test::report();
}
