#include "scene_test_support.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include <thread>
#include "hierro/scene.hpp"

namespace {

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

hierro::Status run_hierarchy_and_cycle() {
  hierro::World scene;
  const auto parent = create_entity(scene, "parent");
  const auto child = create_entity(scene, "child");
  auto& parent_transform = scene.registry().get<hierro::Transform>(parent);
  parent_transform.position = { 1.f, 2.f, 3.f };
  parent_transform.rotation = glm::angleAxis(glm::radians(30.f), glm::vec3(0.f, 1.f, 0.f));
  parent_transform.scale = { 2.f, 1.f, 1.f };
  auto& child_transform = scene.registry().get<hierro::Transform>(child);
  child_transform.position = { 0.f, 1.f, 0.f };
  child_transform.rotation = glm::angleAxis(glm::radians(-20.f), glm::vec3(1.f, 0.f, 0.f));
  child_transform.scale = { 0.5f, 0.5f, 0.5f };
  scene.registry().emplace<hierro::Parent>(child, hierro::Parent { parent });

  hierro::update_world_transforms(scene.registry());
  const auto expected = parent_transform.matrix() * child_transform.matrix();
  const auto actual = scene.registry().get<hierro::GlobalTransform>(child).matrix;
  test::check(matrix_near(expected, actual), "parent-child GlobalTransform composition");

  const auto look =
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f });
  const auto forward = look.rotation * glm::vec3(0.f, 0.f, -1.f);
  test::check(
    glm::length(forward - glm::vec3(0.f, 0.f, -1.f)) < 0.0001f,
    "Transform::looking_at points its forward axis at the target"
  );

  const auto a = create_entity(scene, "cycle_a");
  const auto b = create_entity(scene, "cycle_b");
  scene.registry().emplace<hierro::Parent>(a, hierro::Parent { b });
  scene.registry().emplace<hierro::Parent>(b, hierro::Parent { a });
  hierro::update_world_transforms(scene.registry());
  const auto cycle_matrix = scene.registry().get<hierro::GlobalTransform>(a).matrix;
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

hierro::Status run_free_camera() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::FreeCameraPlugin>();
  const auto camera = app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::FreeCamera {}
  );

  HIERRO_RETURN_IF_ERROR(app.update());
  auto& transform = app.world().registry().get<hierro::Transform>(camera);
  auto& free = app.world().registry().get<hierro::FreeCamera>(camera);
  free.damping = 0.f;
  const auto initial_forward = glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
  test::check(
    glm::length(initial_forward - glm::vec3(0.f, 0.f, -1.f)) < 0.0001f,
    "FreeCamera preserves the looking_at initial direction"
  );

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, false }
  );
  const auto start = transform.position;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(transform.position.z - (start.z - 2.f)) < 0.0001f,
    "FreeCamera moves forward by move_speed * delta_seconds"
  );

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Released, false }
  );
  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, 1.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(free.move_speed - 4.6f) < 0.0001f,
    "FreeCamera scroll adjusts movement speed exponentially"
  );

  app.world().resource<hierro::Time>().paused = true;
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Pressed, false }
  );
  const auto paused_start = transform.position;
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(transform.position.z - (paused_start.z - free.move_speed * 0.5f)) < 0.0001f,
    "FreeCamera uses unscaled delta while Time is paused"
  );
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::W, hierro::ButtonState::Released, false }
  );

  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Right, hierro::ButtonState::Pressed }
  );
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 100.f, 0.f, 100.f, 0.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    app.world().resource<hierro::CursorOptions>().locked,
    "FreeCamera requests cursor lock through CursorOptions"
  );
  const auto turned_forward = glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
  test::check(turned_forward.x > 0.f, "FreeCamera turns right for positive mouse dx");

  const auto continuous_rotation = transform.rotation;
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 40.f, 0.f, 140.f, 0.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    glm::dot(continuous_rotation, transform.rotation) < 0.99999f,
    "FreeCamera keeps consuming mouse deltas while right button remains locked"
  );
  test::check(
    app.world().resource<hierro::CursorOptions>().locked,
    "FreeCamera keeps cursor lock across consecutive mouse-delta frames"
  );

  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Right, hierro::ButtonState::Released }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !app.world().resource<hierro::CursorOptions>().locked,
    "FreeCamera releases cursor lock when right-drag ends"
  );

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::M, hierro::ButtonState::Pressed, false }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    free.cursor_locked && app.world().resource<hierro::CursorOptions>().locked,
    "FreeCamera M toggles a persistent cursor lock"
  );
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::M, hierro::ButtonState::Released, false }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::M, hierro::ButtonState::Pressed, false }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    !free.cursor_locked && !app.world().resource<hierro::CursorOptions>().locked,
    "FreeCamera M releases the persistent cursor lock"
  );

  app.world().resource<hierro::Events<hierro::KeyEvent>>().send(
    hierro::KeyEvent { hierro::Key::Escape, hierro::ButtonState::Pressed, false }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(!app.should_exit(), "FreeCamera does not send AppExit on Escape");
  return hierro::Ok();
}

hierro::Status run_orbit_camera() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.5f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::OrbitCameraPlugin>();
  const auto camera = app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 6.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::OrbitCamera {}
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& transform = app.world().registry().get<hierro::Transform>(camera);
  auto& orbit = app.world().registry().get<hierro::OrbitCamera>(camera);
  orbit.damping = 0.f;

  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Right, hierro::ButtonState::Pressed }
  );
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 100.f, 0.f, 100.f, 0.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    std::abs(orbit.yaw + 0.5f) < 0.0001f && transform.position.x < -1.f,
    "OrbitCamera right-drag orbits around focus"
  );
  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Right, hierro::ButtonState::Released }
  );

  const auto focus_before_pan = orbit.focus;
  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Middle, hierro::ButtonState::Pressed }
  );
  app.world().resource<hierro::Events<hierro::MouseMotionEvent>>().send(
    hierro::MouseMotionEvent { 10.f, 5.f, 10.f, 5.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    glm::length(orbit.focus - focus_before_pan) > 0.01f,
    "OrbitCamera middle-drag pans focus"
  );
  app.world().resource<hierro::Events<hierro::MouseButtonEvent>>().send(
    hierro::MouseButtonEvent { hierro::MouseButton::Middle, hierro::ButtonState::Released }
  );

  const float distance_before_zoom = orbit.distance;
  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, 1.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(orbit.distance < distance_before_zoom, "OrbitCamera scroll zooms in exponentially");
  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, 100.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(orbit.distance >= orbit.min_distance, "OrbitCamera clamps minimum distance");
  app.world().resource<hierro::Events<hierro::MouseScrollEvent>>().send(
    hierro::MouseScrollEvent { 0.f, -100.f }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(orbit.distance <= orbit.max_distance, "OrbitCamera clamps maximum distance");
  return hierro::Ok();
}

hierro::Status run_transform_plugin() {
  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();

  auto& registry = app.world().registry();
  const auto parent = app.world().spawn();
  registry.emplace<hierro::Transform>(parent);
  registry.emplace<hierro::GlobalTransform>(parent);
  registry.get<hierro::Transform>(parent).position = { 1.f, 0.f, 0.f };

  const auto child = app.world().spawn();
  registry.emplace<hierro::Transform>(child);
  registry.emplace<hierro::GlobalTransform>(child);
  registry.get<hierro::Transform>(child).position = { 0.f, 2.f, 0.f };
  registry.emplace<hierro::Parent>(child, hierro::Parent { parent });

  HIERRO_RETURN_IF_ERROR(app.update());
  const auto expected = registry.get<hierro::Transform>(parent).matrix()
    * registry.get<hierro::Transform>(child).matrix();
  const auto actual = registry.get<hierro::GlobalTransform>(child).matrix;
  test::check(
    matrix_near(expected, actual),
    "TransformPlugin updates GlobalTransform during TransformPropagate"
  );
  return hierro::Ok();
}

hierro::Status run_incremental_transform() {
  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();
  auto& world = app.world();
  const auto parent = world.spawn(hierro::Transform { .position = { 1.f, 0.f, 0.f } });
  const auto child = world.spawn(hierro::Transform { .position = { 0.f, 2.f, 0.f } });
  world.set_parent(child, parent);

  bool push_post_update = true;
  app.add_system(hierro::Stage::PostUpdate, [parent, &push_post_update](hierro::World& target) {
    if (push_post_update) {
      target.get_mut<hierro::Transform>(parent).position = { 5.f, 0.f, 0.f };
    }
  });

  HIERRO_RETURN_IF_ERROR(app.update());
  const auto first = world.registry().get<hierro::GlobalTransform>(child).matrix;
  const auto expected_first = world.registry().get<hierro::Transform>(parent).matrix()
    * world.registry().get<hierro::Transform>(child).matrix();
  test::check(matrix_near(expected_first, first), "incremental transforms initialize children");
  test::check(
    std::abs(expected_first[3].x - 5.f) < 0.0001f,
    "PostUpdate Transform writes propagate in the same frame through TransformPropagate"
  );
  push_post_update = false;

  auto child_follows = [&](float expected_x) -> bool {
    const auto expected = world.registry().get<hierro::Transform>(parent).matrix()
      * world.registry().get<hierro::Transform>(child).matrix();
    return matrix_near(expected, world.registry().get<hierro::GlobalTransform>(child).matrix)
      && std::abs(expected[3].x - expected_x) < 0.0001f;
  };

  world.get_mut<hierro::Transform>(parent).position = { 7.f, 0.f, 0.f };
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    child_follows(7.f),
    "World::get_mut marks the component dirty and propagates to children"
  );

  auto* mutable_parent = world.try_get_mut<hierro::Transform>(parent);
  test::check(mutable_parent != nullptr, "World::try_get_mut resolves a live component");
  if (mutable_parent) {
    mutable_parent->position = { 9.f, 0.f, 0.f };
  }
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(child_follows(9.f), "World::try_get_mut marks the component dirty");

  const auto modified = world.modify<hierro::Transform>(parent, [](hierro::Transform& transform) {
    transform.position = { 11.f, 0.f, 0.f };
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    modified && child_follows(11.f),
    "World::modify runs the callback and marks the component dirty"
  );

  // Raw registry writes must be paired with World::mark_changed.
  world.registry().get<hierro::Transform>(parent).position = { 13.f, 0.f, 0.f };
  world.mark_changed<hierro::Transform>(parent);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    child_follows(13.f),
    "mark_changed publishes raw registry Transform writes to propagation"
  );

  const auto bare = world.spawn();
  test::check(
    !world.modify<hierro::Transform>(bare, [](hierro::Transform&) {})
      && world.try_get_mut<hierro::Transform>(bare) == nullptr,
    "mutability helpers reject entities without the component"
  );

  // A clean frame must not overwrite derived data: this proves the O(1) early
  // out without adding instrumentation to production code.
  world.registry().get<hierro::GlobalTransform>(child).matrix = glm::mat4(1.f);
  HIERRO_RETURN_IF_ERROR(app.update());
  test::check(
    world.registry().get<hierro::GlobalTransform>(child).matrix == glm::mat4(1.f),
    "a clean frame skips GlobalTransform recomputation"
  );
  return hierro::Ok();
}

hierro::Status run_visibility() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    make_mesh_asset(scene, resources, "visibility_triangle", make_triangle())
  );

  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().emplace<hierro::DirectionalLight>(create_entity(scene, "light"));

  const auto parent = create_entity(scene, "hidden_parent");
  const auto child = create_entity(scene, "inherited_child");
  scene.set_parent(child, parent);
  scene.registry().emplace<hierro::Visibility>(parent, hierro::Visibility::Hidden);
  scene.registry().emplace<hierro::MeshRenderer>(parent, hierro::MeshRenderer { mesh, {}, true });
  scene.registry().emplace<hierro::MeshRenderer>(child, hierro::MeshRenderer { mesh, {}, true });

  hierro::update_visibility(scene.registry());
  test::check(
    !scene.registry().get<hierro::InheritedVisibility>(parent).visible
      && !scene.registry().get<hierro::InheritedVisibility>(child).visible,
    "a hidden parent hides its inherited child"
  );

  scene.registry().emplace_or_replace<hierro::Visibility>(child, hierro::Visibility::Visible);
  hierro::update_visibility(scene.registry());
  test::check(
    !scene.registry().get<hierro::InheritedVisibility>(child).visible,
    "explicit Visible cannot escape a hidden parent"
  );

  scene.registry().emplace_or_replace<hierro::Visibility>(parent, hierro::Visibility::Visible);
  hierro::update_visibility(scene.registry());
  test::check(
    scene.registry().get<hierro::InheritedVisibility>(child).visible,
    "a visible parent restores an explicit Visible child"
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  test::check(
    scene.registry().ctx().get<hierro::FrameDraws>().items.size() == 2,
    "visibility propagation keeps visible meshes in extraction"
  );

  const auto legacy_parent = create_entity(scene, "legacy_hidden");
  const auto legacy_child = create_entity(scene, "legacy_child");
  scene.registry().emplace<hierro::Parent>(legacy_child, hierro::Parent { legacy_parent });
  scene.registry().emplace<hierro::Visibility>(legacy_parent, hierro::Visibility::Hidden);
  scene.registry().emplace<hierro::Visibility>(legacy_child, hierro::Visibility::Inherited);
  hierro::update_visibility(scene.registry());
  test::check(
    !scene.registry().get<hierro::InheritedVisibility>(legacy_child).visible,
    "visibility inheritance falls back to Parent links without Children"
  );

  scene.registry().emplace_or_replace<hierro::Visibility>(parent, hierro::Visibility::Hidden);
  hierro::update_visibility(scene.registry());
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  test::check(
    scene.registry().ctx().get<hierro::FrameDraws>().items.empty(),
    "extract skips meshes hidden by inherited visibility"
  );
  return hierro::Ok();
}

hierro::Status run_extract_revision_cache() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    make_mesh_asset(scene, resources, "revision_mesh", make_triangle())
  );
  auto& materials = scene.registry().ctx().emplace<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.base_color = { 0.8f, 0.2f, 0.1f, 1.f };
  const auto material_handle = materials.add(material);
  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  const auto entity = create_entity(scene, "draw");
  scene.registry().emplace<hierro::MeshRenderer>(
    entity,
    hierro::MeshRenderer { mesh, material_handle, true }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const uint64_t first_revision =
    scene.registry().ctx().get<hierro::FrameDraws>().revision;
  test::check(first_revision != 0, "initial extraction publishes a draw revision");
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  test::check(
    scene.registry().ctx().get<hierro::FrameDraws>().revision == first_revision,
    "unchanged extraction keeps the draw revision stable"
  );

  scene.registry().get<hierro::Transform>(entity).position.x = 0.25f;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const uint64_t moved_revision =
    scene.registry().ctx().get<hierro::FrameDraws>().revision;
  test::check(
    moved_revision > first_revision,
    "changed draw transforms bump the draw revision"
  );

  scene.registry().get<hierro::MeshRenderer>(entity).visible = false;
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  test::check(
    scene.registry().ctx().get<hierro::FrameDraws>().revision > moved_revision,
    "changed visibility bumps the draw revision"
  );
  return hierro::Ok();
}

hierro::Status run_render_layers() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(auto mesh, make_mesh_asset(scene, resources, "layer_triangle", make_triangle()));

  const auto primary = create_entity(scene, "primary");
  scene.registry().emplace<hierro::Camera>(primary);
  const auto secondary = create_entity(scene, "secondary");
  scene.registry().emplace<hierro::Camera>(
    secondary,
    hierro::Camera {
      .active = true,
      .order = 1,
      .target =
        hierro::CameraTarget {
          .kind = hierro::CameraTargetKind::Image,
          .image_name = "camera.layers",
          .extent = { 16, 16 },
        },
      .layers = hierro::RenderLayers::layer(1),
    }
  );

  const auto layer0 = create_entity(scene, "layer0");
  scene.registry().emplace<hierro::RenderLayers>(layer0, hierro::RenderLayers::layer(0));
  scene.registry().emplace<hierro::MeshRenderer>(layer0, hierro::MeshRenderer { mesh, {}, true });
  const auto layer1 = create_entity(scene, "layer1");
  scene.registry().emplace<hierro::RenderLayers>(layer1, hierro::RenderLayers::layer(1));
  scene.registry().emplace<hierro::MeshRenderer>(layer1, hierro::MeshRenderer { mesh, {}, true });

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  const auto& views = scene.registry().ctx().get<hierro::FrameViews>();
  test::check(
    draws.items.size() == 1 && draws.all_items.size() == 2,
    "the primary FrameDraws list is filtered while all_items keeps every layer"
  );
  test::check(
    draws.items.front().layers.intersects(hierro::RenderLayers::layer(0)),
    "the primary camera sees only its RenderLayers mask"
  );
  test::check(
    views.views.size() == 2 && views.views[0].target.kind == hierro::CameraTargetKind::PrimarySurface
      && views.views[1].target.kind == hierro::CameraTargetKind::Image
      && views.views[1].layers.intersects(hierro::RenderLayers::layer(1)),
    "FrameViews carries the primary and offscreen camera layers"
  );
  return hierro::Ok();
}

hierro::Status run_extract_filtering() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  auto& resources = renderer->resources();

  HIERRO_ASSIGN_OR_RETURN(auto mesh, make_mesh_asset(scene, resources, "triangle", make_triangle()));
  HIERRO_ASSIGN_OR_RETURN(auto stale_handle, resources.add_mesh("stale", make_triangle()));
  const auto stale_mesh = hierro::register_mesh_asset(scene, stale_handle);
  HIERRO_RETURN_IF_ERROR(resources.destroy(stale_handle));

  const auto camera_entity = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera_entity);

  const auto visible = create_entity(scene, "visible");
  scene.registry().emplace<hierro::MeshRenderer>(visible, hierro::MeshRenderer { mesh, {}, true });

  const auto hidden = create_entity(scene, "hidden");
  scene.registry().emplace<hierro::MeshRenderer>(hidden, hierro::MeshRenderer { mesh, {}, false });

  const auto stale = create_entity(scene, "stale");
  scene.registry().emplace<hierro::MeshRenderer>(
    stale,
    hierro::MeshRenderer { stale_mesh, {}, true }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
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
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  hierro::World scene;
  auto& resources = renderer->resources();

  HIERRO_ASSIGN_OR_RETURN(auto mesh, make_mesh_asset(scene, resources, "triangle", make_triangle()));
  auto& materials = scene.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial red;
  red.base_color = { 1.f, 0.f, 0.f, 1.f };
  hierro::StandardMaterial green;
  green.base_color = { 0.f, 1.f, 0.f, 1.f };
  const auto red_material = materials.add(red);
  const auto green_material = materials.add(green);
  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  for (float x : { -0.35f, 0.35f }) {
    const auto entity = create_entity(scene);
    scene.registry().get<hierro::Transform>(entity).position = { x, 0.f, 0.f };
    scene.registry().emplace<hierro::MeshRenderer>(
      entity,
      hierro::MeshRenderer { mesh, x < 0.f ? red_material : green_material, true }
    );
  }
  const auto light_entity = create_entity(scene, "light");
  scene.registry().emplace<hierro::DirectionalLight>(light_entity);

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, float(W) / float(H)));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  const auto& camera_frame = scene.registry().ctx().get<hierro::FrameCamera>();
  test::check(draws.items.size() == 2, "extract flattens all visible scene draws");

  auto& graph = renderer->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("scene").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene_mesh.spv"));
  pass.on_execute([&draws, &camera_frame](hierro::RenderContext& ctx) -> hierro::Status {
    for (const auto& draw : draws.items) {
      SceneUbo ubo { draw.model, camera_frame.view, camera_frame.proj };
      HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(ScenePush { draw.mesh.verts, draw.mesh.indices, ubo_address, draw.base_color });
      ctx.draw(draw.mesh.index_count);
    }
    return hierro::Ok();
  });

  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, renderer->readback_image(color));
  test::check(readback.width == W && readback.height == H, "scene readback extent");

  const auto pixel = [&readback](uint32_t x, uint32_t y, uint32_t channel) {
    return readback.pixels[(size_t(y) * readback.width + x) * 4 + channel];
  };
  const bool left_red = pixel(18, 32, 0) > 200 && pixel(18, 32, 1) < 50;
  const bool right_green = pixel(46, 32, 1) > 200 && pixel(46, 32, 0) < 50;
  test::check(left_red, "scene draw reaches the left pixel region");
  test::check(right_green, "scene draw reaches the right pixel region");
  return hierro::Ok();
}

hierro::Status run_orthographic_camera() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 32, 32 }));
  hierro::World scene;
  const auto camera_entity = create_entity(scene, "ortho_camera");
  scene.registry().get<hierro::Transform>(camera_entity).position = { 0.f, 0.f, 5.f };
  auto camera = hierro::Camera::orthographic(10.f, -100.f, 100.f);
  test::check(
    camera.projection == hierro::CameraProjection::Orthographic
      && std::abs(camera.ortho_height - 10.f) < 0.001f,
    "Camera::orthographic selects the orthographic projection"
  );
  scene.registry().emplace<hierro::Camera>(camera_entity, camera);
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), renderer->resources(), 2.f));
  const auto& frame = scene.registry().ctx().get<hierro::FrameCamera>();
  const auto projection = camera.projection_matrix(2.f);
  const auto center = projection * glm::vec4(0.f, 0.f, 0.f, 1.f);
  const auto right = projection * glm::vec4(10.f, 0.f, 0.f, 1.f);
  const auto top = projection * glm::vec4(0.f, 5.f, 0.f, 1.f);
  test::check(
    std::abs(center.x) < 0.001f && std::abs(center.y) < 0.001f
      && std::abs(center.z - 0.5f) < 0.001f,
    "orthographic projection maps the view center to [0,1] depth"
  );
  test::check(
    std::abs(right.x - 1.f) < 0.001f && std::abs(top.y + 1.f) < 0.001f,
    "orthographic projection uses the requested aspect and Vulkan Y flip"
  );
  test::check(
    matrix_near(frame.proj_unjittered, projection),
    "extract_scene forwards the orthographic projection to FrameCamera"
  );
  return hierro::Ok();
}

hierro::Status run_billboards() {
  hierro::App app;
  app.add_plugin<hierro::TransformPlugin>();
  app.add_plugin<hierro::BillboardPlugin>();
  const auto camera =
    app.world().spawn(hierro::Transform::from_xyz(0.f, 6.f, 5.f), hierro::Camera {});
  const auto cylindrical = app.world().spawn(
    hierro::Transform { .position = { 0.f, 0.f, 0.f }, .scale = { 2.f, 3.f, 4.f } },
    hierro::Billboard { hierro::BillboardMode::CylindricalY }
  );
  const auto spherical = app.world().spawn(
    hierro::Transform { .position = { 1.f, 2.f, 3.f } },
    hierro::Billboard { hierro::BillboardMode::Spherical }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& registry = app.world().registry();
  const auto camera_position = glm::vec3(registry.get<hierro::GlobalTransform>(camera).matrix[3]);
  const auto cylindrical_world = registry.get<hierro::GlobalTransform>(cylindrical).matrix;
  const glm::vec3 cylindrical_forward = glm::normalize(glm::vec3(cylindrical_world[2]));
  glm::vec3 cylindrical_expected = camera_position - glm::vec3(cylindrical_world[3]);
  cylindrical_expected.y = 0.f;
  cylindrical_expected = glm::normalize(cylindrical_expected);
  test::check(
    glm::dot(cylindrical_forward, cylindrical_expected) > 0.999f
      && std::abs(cylindrical_forward.y) < 0.001f,
    "Billboard CylindricalY faces the camera around the world Y axis"
  );
  test::check(
    std::abs(glm::length(glm::vec3(cylindrical_world[0])) - 2.f) < 0.001f
      && std::abs(glm::length(glm::vec3(cylindrical_world[1])) - 3.f) < 0.001f
      && std::abs(glm::length(glm::vec3(cylindrical_world[2])) - 4.f) < 0.001f,
    "Billboard preserves world translation and scale"
  );
  const auto spherical_world = registry.get<hierro::GlobalTransform>(spherical).matrix;
  const glm::vec3 spherical_forward = glm::normalize(glm::vec3(spherical_world[2]));
  const glm::vec3 spherical_expected =
    glm::normalize(camera_position - glm::vec3(spherical_world[3]));
  test::check(
    glm::dot(spherical_forward, spherical_expected) > 0.999f,
    "Billboard Spherical faces the camera from every direction"
  );
  return hierro::Ok();
}

void check_procedural_mesh(const char* name, const hierro::MeshData& mesh) {
  const std::string triangle_message = std::string(name) + " has valid triangle data";
  test::check(
    !mesh.vertices.empty() && !mesh.indices.empty() && mesh.indices.size() % 3 == 0,
    triangle_message.c_str()
  );
  bool valid = true;
  for (const auto& vertex : mesh.vertices) {
    const auto finite = [](const glm::vec3& value) {
      return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    const glm::vec3 tangent(vertex.tangent);
    valid = valid && finite(vertex.pos) && finite(vertex.normal) && finite(tangent)
      && std::isfinite(vertex.tangent.w) && std::abs(glm::length(vertex.normal) - 1.f) < 0.01f
      && std::abs(glm::length(tangent) - 1.f) < 0.01f;
  }
  for (const auto index : mesh.indices) {
    valid = valid && index < mesh.vertices.size();
  }
  const std::string finite_message =
    std::string(name) + " has finite normals, tangents and indices";
  test::check(valid, finite_message.c_str());
}

hierro::Status run_procedural_meshes() {
  check_procedural_mesh("plane", hierro::MeshData::plane(2.f, 3.f, 4, 2));
  check_procedural_mesh("cylinder", hierro::MeshData::cylinder(0.5f, 2.f, 24));
  check_procedural_mesh("capsule", hierro::MeshData::capsule(0.35f, 1.5f, 24, 8));
  check_procedural_mesh("torus", hierro::MeshData::torus(0.5f, 0.2f, 24, 16));
  return hierro::Ok();
}

hierro::Status run_secondary_cameras() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::World scene;
  auto& resources = renderer->resources();

  const auto primary_low = create_entity(scene, "primary_low");
  scene.registry().emplace<hierro::Camera>(
    primary_low,
    hierro::Camera {
      .fov_y_deg = 60.f,
      .order = 2,
    }
  );
  const auto primary = create_entity(scene, "primary");
  scene.registry().emplace<hierro::Camera>(
    primary,
    hierro::Camera {
      .fov_y_deg = 55.f,
      .order = 0,
    }
  );

  const auto secondary_b = create_entity(scene, "secondary_b");
  scene.registry().emplace<hierro::Camera>(
    secondary_b,
    hierro::Camera {
      .active = true,
      .order = 2,
      .target =
        hierro::CameraTarget {
          .kind = hierro::CameraTargetKind::Image,
          .image_name = "camera.secondary_b",
          .extent = { 640, 480 },
          .format = hierro::Format::eR8G8B8A8Srgb,
        },
    }
  );
  const auto secondary_a = create_entity(scene, "secondary_a");
  scene.registry().emplace<hierro::Camera>(
    secondary_a,
    hierro::Camera {
      .active = true,
      .order = 1,
      .target =
        hierro::CameraTarget {
          .kind = hierro::CameraTargetKind::Image,
          .image_name = "camera.secondary_a",
          .extent = { 320, 160 },
          .format = hierro::Format::eR8G8B8A8Srgb,
        },
    }
  );
  const auto inactive_secondary = create_entity(scene, "inactive_secondary");
  scene.registry().emplace<hierro::Camera>(
    inactive_secondary,
    hierro::Camera {
      .active = false,
      .order = 0,
      .target =
        hierro::CameraTarget {
          .kind = hierro::CameraTargetKind::Image,
          .image_name = "camera.inactive",
          .extent = { 128, 128 },
        },
    }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 2.f));
  const auto& main_camera = scene.registry().ctx().get<hierro::FrameCamera>();
  test::check(
    main_camera.valid && main_camera.fov_y_deg == 55.f,
    "extract selects the lowest-order primary Camera for FrameCamera"
  );
  test::check(
    std::abs(main_camera.aspect_ratio - 2.f) < 1.e-6f,
    "FrameCamera keeps the primary window aspect ratio"
  );

  const auto& views = scene.registry().ctx().get<hierro::FrameViews>();
  test::check(
    views.views.size() == 4,
    "FrameViews includes every active primary-window and offscreen camera"
  );
  const auto find_view = [&views](std::string_view image_name) -> const hierro::FrameCamera* {
    for (const auto& view : views.views) {
      if (view.target.image_name == image_name) {
        return &view;
      }
    }
    return nullptr;
  };
  const auto* secondary_a_view = find_view("camera.secondary_a");
  const auto* secondary_b_view = find_view("camera.secondary_b");
  test::check(
    views.views[0].entity == primary
      && std::is_sorted(
        views.views.begin(),
        views.views.end(),
        [](const auto& a, const auto& b) { return a.order < b.order; }
      ),
    "FrameViews sorts cameras by order across target kinds"
  );
  test::check(
    secondary_a_view && secondary_a_view->order == 1 && secondary_b_view
      && secondary_b_view->order == 2,
    "offscreen cameras keep their target descriptors and order"
  );
  test::check(
    secondary_a_view && std::abs(secondary_a_view->aspect_ratio - 2.f) < 1.e-6f && secondary_b_view
      && std::abs(secondary_b_view->aspect_ratio - 4.f / 3.f) < 1.e-6f,
    "offscreen camera projections use their own target extents"
  );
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
  HIERRO_RETURN_IF_ERROR(app.finish());
  app.world().resource<hierro::Environment>().ambient_intensity = 0.f;

  HIERRO_ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(app.world(), gltf_path));
  const auto second_gltf_path = directory / "triangle_two.gltf";
  std::filesystem::copy_file(gltf_path, second_gltf_path, fs_error);
  if (fs_error) {
    return hierro::IoError("failed to copy the second glTF test file");
  }
  HIERRO_ASSIGN_OR_RETURN(auto second_loaded, hierro::load_gltf(app.world(), second_gltf_path));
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

  HIERRO_RETURN_IF_ERROR(app.update());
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
    child_entity != entt::null && registry.all_of<hierro::GlobalTransform>(child_entity),
    "glTF nodes receive GlobalTransform"
  );
  if (child_entity != entt::null) {
    const auto& world_transform = registry.get<hierro::GlobalTransform>(child_entity);
    const glm::vec3 position = world_transform.matrix[3];
    test::check(
      std::abs(position.x - 1.f) < 0.001f && std::abs(position.y - 2.f) < 0.001f
        && std::abs(position.z) < 0.001f,
      "glTF parent-child transforms compose into the child world position"
    );
  }

  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  size_t lit_pixels = 0;
  for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
    if (int(readback.pixels[i]) + int(readback.pixels[i + 1]) + int(readback.pixels[i + 2]) > 20) {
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
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(app.world(), glb_path));
  test::check(loaded.materials.size() == 1, "GLB imports its material");
  test::check(loaded.textures.size() == 2, "GLB decodes embedded images per color space");
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  auto& materials = app.world().resource<hierro::Assets<hierro::StandardMaterial>>();
  const hierro::StandardMaterial* material =
    loaded.materials.empty() ? nullptr : materials.get(loaded.materials.front());
  test::check(material != nullptr, "GLB material is registered");
  if (material && render) {
    const auto albedo_handle =
      hierro::resolve_texture_handle(app.world(), material->albedo_texture);
    const auto metallic_roughness_handle =
      hierro::resolve_texture_handle(app.world(), material->metallic_roughness_texture);
    const auto normal_handle =
      hierro::resolve_texture_handle(app.world(), material->normal_texture);
    auto* albedo = render->resources().get(albedo_handle);
    auto* metallic_roughness = render->resources().get(metallic_roughness_handle);
    test::check(albedo != nullptr, "GLB base color texture asset resolves to a GPU texture");
    test::check(metallic_roughness != nullptr, "GLB metallic-roughness texture asset resolves");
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
    auto* normal = render->resources().get(normal_handle);
    test::check(
      normal != nullptr && normal->info().format == hierro::Format::eR8G8B8A8Unorm,
      "GLB normal texture uses linear UNORM"
    );
    test::check(
      loaded.textures.size() == 2 && loaded.textures.front().valid(),
      "GLB blueprint exposes TextureAsset handles"
    );
  }
  test::check(!loaded.meshes.empty(), "GLB imports its mesh");

  std::filesystem::remove_all(directory, fs_error);
  return hierro::Ok();
}

hierro::Status run_async_gltf_loading() {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto directory =
    std::filesystem::temp_directory_path() / ("hierro_async_" + std::to_string(unique));
  std::error_code fs_error;
  if (!std::filesystem::create_directories(directory, fs_error) || fs_error) {
    return hierro::IoError("failed to create async glTF test directory");
  }
  const auto bin_path = directory / "triangle.bin";
  const auto gltf_path = directory / "triangle.gltf";
  const float positions[] = {
    -0.5f, -0.5f, 0.f, 0.5f, -0.5f, 0.f, 0.f, 0.5f, 0.f,
  };
  const float normals[] = {
    0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f,
  };
  const uint16_t indices[] = { 0, 1, 2 };
  {
    std::ofstream bin(bin_path, std::ios::binary);
    bin.write(reinterpret_cast<const char*>(positions), sizeof(positions));
    bin.write(reinterpret_cast<const char*>(normals), sizeof(normals));
    bin.write(reinterpret_cast<const char*>(indices), sizeof(indices));
  }
  {
    std::ofstream gltf(gltf_path);
    gltf << R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "name": "async_node", "mesh": 0 } ],
  "materials": [ { "pbrMetallicRoughness": { "baseColorFactor": [ 0.2, 0.8, 0.3, 1.0 ] } } ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "NORMAL": 1 }, "indices": 2, "material": 0 } ] } ],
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
  }

  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 16, 16 });
  app.add_plugin<hierro::AssetPlugin>();
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  app.world().spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 2.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  HIERRO_RETURN_IF_ERROR(app.finish());
  auto& server = app.world().resource<hierro::AssetServer>();
  const auto handle = server.load<hierro::GltfAsset>(app.world(), gltf_path);
  test::check(handle.valid(), "AssetServer returns a GltfAsset handle");
  test::check(
    server.load_state(handle) == hierro::LoadState::Loading,
    "GltfAsset begins in Loading"
  );
  for (uint32_t frame = 0; frame < 2000 && server.load_state(handle) == hierro::LoadState::Loading;
       ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  test::check(
    server.load_state(handle) == hierro::LoadState::Loaded,
    "AssetServer completes async glTF blueprint loading"
  );
  auto* assets = app.world().try_resource<hierro::Assets<hierro::GltfAsset>>();
  test::check(assets != nullptr && assets->contains(handle), "GltfAsset blueprint is committed");
  const auto* asset = assets ? assets->get(handle) : nullptr;
  const auto canonical_gltf_path = std::filesystem::weakly_canonical(gltf_path, fs_error);
  test::check(
    asset && asset->path == canonical_gltf_path && asset->nodes.size() == 1
      && asset->roots.size() == 1 && asset->meshes.size() == 1,
    "GltfAsset carries path and CPU node topology"
  );
  test::check(
    asset && asset->nodes[0].primitives.size() == 1 && asset->nodes[0].primitives[0].mesh.valid(),
    "GltfAsset binds shared primitive handles"
  );
  const auto& events =
    app.world().resource<hierro::Events<hierro::AssetEvent<hierro::GltfAsset>>>();
  bool found = false;
  const auto consume = [&](const hierro::AssetEvent<hierro::GltfAsset>& value) {
    found = found || (value.handle == handle && value.kind == hierro::AssetEventKind::Added);
  };
  for (const auto& value : events.previous()) {
    consume(value);
  }
  for (const auto& value : events.current()) {
    consume(value);
  }
  test::check(found, "AssetServer emits Added for the glTF blueprint");

  auto loaded = hierro::load_gltf(app.world(), gltf_path, "sync");
  test::check(static_cast<bool>(loaded), "sync glTF wrapper still works");
  if (loaded && asset) {
    test::check(
      loaded->nodes.size() == asset->nodes.size() && loaded->meshes.size() == asset->meshes.size(),
      "async and sync glTF node/mesh counts agree"
    );
  }

  if (asset) {
    HIERRO_ASSIGN_OR_RETURN(auto first, hierro::instantiate_gltf(app.world(), *asset));
    HIERRO_ASSIGN_OR_RETURN(auto second, hierro::instantiate_gltf(app.world(), *asset));
    test::check(
      first.root != second.root && first.root != entt::null && second.root != entt::null,
      "instantiate_gltf creates independent roots"
    );
    test::check(
      std::find(first.entities.begin(), first.entities.end(), second.root) == first.entities.end()
        && std::find(second.entities.begin(), second.entities.end(), first.root)
          == second.entities.end(),
      "instantiated glTF trees do not share entities"
    );
    test::check(
      first.nodes.size() == asset->nodes.size() && second.nodes.size() == asset->nodes.size()
        && first.nodes[0] != second.nodes[0],
      "instantiated glTF node maps are independent"
    );
    const auto shared_mesh = asset->nodes[0].primitives[0].mesh;
    const auto shared_material = asset->nodes[0].primitives[0].material;
    const auto* first_renderer =
      app.world().registry().try_get<hierro::MeshRenderer>(first.nodes[0]);
    const auto* second_renderer =
      app.world().registry().try_get<hierro::MeshRenderer>(second.nodes[0]);
    test::check(
      first_renderer && second_renderer && first_renderer->mesh == shared_mesh
        && second_renderer->mesh == shared_mesh && first_renderer->material == shared_material
        && second_renderer->material == shared_material,
      "instances share blueprint mesh and material handles"
    );

    auto* render = app.world().try_resource<hierro::RenderDevice>();
    const auto shared_mesh_handle = hierro::resolve_mesh_handle(app.world(), shared_mesh);
    const uint32_t mesh_refs = render ? render->resources().ref_count(shared_mesh_handle) : 0u;
    app.world().despawn_recursive(first.root);
    const uint32_t mesh_refs_after_one =
      render ? render->resources().ref_count(shared_mesh_handle) : 0u;
    test::check(
      render && render->resources().get(shared_mesh_handle) != nullptr && mesh_refs == 1
        && mesh_refs_after_one == 1,
      "MeshAsset keeps the shared GPU mesh alive across instance destruction"
    );
    test::check(
      app.world().registry().valid(second.root) && app.world().registry().valid(second.nodes[0]),
      "destroying one instance leaves the other tree intact"
    );
    app.world().despawn_recursive(second.root);
    test::check(
      render && render->resources().get(shared_mesh_handle) != nullptr,
      "the cached blueprint keeps shared GPU resources alive"
    );

    const auto handle_root_a =
      app.world().spawn(hierro::Transform::from_xyz(2.f, 0.f, 0.f), hierro::SceneRoot { handle });
    const auto handle_root_b =
      app.world().spawn(hierro::Transform::from_xyz(-2.f, 0.f, 0.f), hierro::SceneRoot { handle });
    HIERRO_RETURN_IF_ERROR(app.update());
    auto& registry = app.world().registry();
    const auto& root_a = registry.get<hierro::SceneRoot>(handle_root_a);
    const auto& root_b = registry.get<hierro::SceneRoot>(handle_root_b);
    const auto tree_a = root_a.instance_root;
    const auto tree_b = root_b.instance_root;
    test::check(
      root_a.state == hierro::SceneRootState::Ready
        && root_b.state == hierro::SceneRootState::Ready,
      "two SceneRoot(handle) instances sharing one GltfAsset become Ready"
    );
    test::check(
      root_a.handle == handle && root_b.handle == handle && tree_a != entt::null
        && tree_b != entt::null && tree_a != tree_b,
      "shared SceneRoot handles instantiate independent entity trees"
    );
    test::check(
      registry.valid(tree_a) && registry.valid(tree_b)
        && registry.try_get<hierro::Parent>(tree_a) != nullptr
        && registry.get<hierro::Parent>(tree_a).entity == handle_root_a
        && registry.get<hierro::Parent>(tree_b).entity == handle_root_b,
      "each shared SceneRoot attaches its own hierarchy under its own entity"
    );
    app.world().despawn_recursive(tree_a);
    test::check(
      registry.valid(tree_b) && registry.valid(handle_root_b),
      "destroying one shared SceneRoot tree leaves the other instance intact"
    );
  }

  const auto missing = server.load<hierro::GltfAsset>(app.world(), directory / "missing.gltf");
  for (uint32_t frame = 0; frame < 2000 && server.load_state(missing) == hierro::LoadState::Loading;
       ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  test::check(
    server.load_state(missing) == hierro::LoadState::Failed,
    "missing async glTF reports Failed"
  );
  test::check(!server.last_error(missing).empty(), "missing async glTF stores an error message");

  auto* scene_render = app.world().try_resource<hierro::RenderDevice>();
  const auto meshes_before_roots = scene_render ? scene_render->resources().stats().meshes : 0u;
  const auto sync_root = app.world().spawn(
    hierro::Transform {},
    hierro::Visibility::Hidden,
    hierro::SceneRoot(gltf_path, true)
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& root = app.world().registry().get<hierro::SceneRoot>(sync_root);
  test::check(
    root.state == hierro::SceneRootState::Ready && root.instance_root != entt::null,
    "SceneRoot sync loading becomes Ready"
  );
  test::check(root.handle == handle, "SceneRoot reuses the cached glTF blueprint");
  test::check(
    app.world().registry().try_get<hierro::Parent>(root.instance_root) != nullptr
      && app.world().registry().get<hierro::Parent>(root.instance_root).entity == sync_root,
    "SceneRoot attaches the loaded hierarchy as a child"
  );
  const auto* inherited =
    app.world().registry().try_get<hierro::InheritedVisibility>(root.instance_root);
  test::check(
    inherited != nullptr && !inherited->visible,
    "SceneRoot hierarchy inherits Hidden visibility from its parent"
  );
  test::check(
    app.world().registry().all_of<hierro::Transient>(root.instance_root),
    "SceneRoot instance root is tagged Transient for scene export exclusion"
  );
  const auto sync_instance_root = root.instance_root;

  // The same path is already cached, so a second SceneRoot instantiates
  // immediately instead of queueing another load.
  const auto async_root =
    app.world().spawn(hierro::Transform {}, hierro::SceneRoot(gltf_path, false));
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& async_state = app.world().registry().get<hierro::SceneRoot>(async_root);
  test::check(
    async_state.state == hierro::SceneRootState::Ready && async_state.instance_root != entt::null
      && async_state.instance_root != sync_instance_root,
    "second SceneRoot instantiates an independent tree from the cache"
  );
  test::check(
    scene_render && scene_render->resources().stats().meshes == meshes_before_roots,
    "SceneRoots sharing a path perform zero duplicate GPU mesh uploads"
  );

  const auto missing_root =
    app.world().spawn(hierro::Transform {}, hierro::SceneRoot(directory / "missing.gltf", true));
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto& failed_root = app.world().registry().get<hierro::SceneRoot>(missing_root);
  test::check(
    failed_root.state == hierro::SceneRootState::Failed && !failed_root.error.empty(),
    "SceneRoot records a failed sync load"
  );

  const auto orphan_path = directory / "triangle_orphan.gltf";
  std::filesystem::copy_file(
    gltf_path,
    orphan_path,
    std::filesystem::copy_options::overwrite_existing
  );
  const auto orphan_root =
    app.world().spawn(hierro::Transform {}, hierro::SceneRoot(orphan_path, false));
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto orphan_handle = app.world().registry().get<hierro::SceneRoot>(orphan_root).handle;
  test::check(orphan_handle.valid(), "orphan SceneRoot starts an async load");
  app.world().despawn_recursive(orphan_root);
  for (uint32_t frame = 0;
       frame < 2000 && server.load_state(orphan_handle) == hierro::LoadState::Loading;
       ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  test::check(
    server.load_state(orphan_handle) == hierro::LoadState::Loaded,
    "orphan SceneRoot load completes after its entity is despawned"
  );
  auto* orphan_assets = app.world().try_resource<hierro::Assets<hierro::GltfAsset>>();
  const auto* orphan_asset = orphan_assets ? orphan_assets->get(orphan_handle) : nullptr;
  test::check(
    orphan_asset && orphan_asset->path == std::filesystem::weakly_canonical(orphan_path, fs_error)
      && !orphan_asset->nodes.empty(),
    "orphan SceneRoot completion caches a reusable blueprint without spawning entities"
  );

  std::filesystem::remove_all(directory, fs_error);
  return hierro::Ok();
}

hierro::Status run_gltf_lights_and_cameras() {
  const auto unique = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto path = std::filesystem::temp_directory_path()
    / ("hierro_gltf_lights_" + std::to_string(unique) + ".gltf");
  {
    std::ofstream file(path);
    file << R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_lights_punctual" ],
  "extensions": {
    "KHR_lights_punctual": {
      "lights": [
        { "type": "directional", "color": [ 1.0, 0.9, 0.8 ], "intensity": 2.0 },
        { "type": "point", "color": [ 0.2, 0.8, 1.0 ], "intensity": 50.0 },
        { "type": "spot", "color": [ 1.0, 1.0, 1.0 ], "intensity": 10.0, "range": 12.0,
          "spot": { "innerConeAngle": 0.3, "outerConeAngle": 0.6 } }
      ]
    }
  },
  "cameras": [
    { "type": "perspective",
      "perspective": { "yfov": 1.0, "znear": 0.1, "zfar": 30.0 } },
    { "type": "orthographic",
      "orthographic": { "xmag": 4.0, "ymag": 3.0, "znear": 0.2, "zfar": 100.0 } }
  ],
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 1, 2, 3, 4 ] } ],
  "nodes": [
    { "name": "sun", "rotation": [ 0.0, 0.7071068, 0.0, 0.7071068 ],
      "extensions": { "KHR_lights_punctual": { "light": 0 } } },
    { "name": "lamp", "translation": [ 1.0, 2.0, 3.0 ],
      "extensions": { "KHR_lights_punctual": { "light": 1 } } },
    { "name": "spot", "translation": [ 0.0, 3.0, 0.0 ],
      "extensions": { "KHR_lights_punctual": { "light": 2 } } },
    { "name": "perspective_camera", "camera": 0, "translation": [ 0.0, 0.0, 5.0 ] },
    { "name": "orthographic_camera", "camera": 1, "translation": [ 0.0, 0.0, 6.0 ] }
  ]
})";
    if (!file) {
      return hierro::IoError("failed to write the glTF light/camera test file");
    }
  }

  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  hierro::World scene;
  scene.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  HIERRO_ASSIGN_OR_RETURN(auto handle, hierro::load_gltf_asset(scene, path));
  auto* assets = scene.try_resource<hierro::Assets<hierro::GltfAsset>>();
  const auto* asset = assets ? assets->get(handle) : nullptr;
  test::check(
    asset && asset->lights.size() == 3 && asset->cameras.size() == 2,
    "glTF blueprint imports KHR_lights_punctual lights and cameras"
  );
  if (!asset) {
    std::error_code error;
    std::filesystem::remove(path, error);
    return hierro::Ok();
  }

  std::array<uint32_t, 5> node_indices { UINT32_MAX,
                                         UINT32_MAX,
                                         UINT32_MAX,
                                         UINT32_MAX,
                                         UINT32_MAX };
  for (size_t i = 0; i < asset->nodes.size(); ++i) {
    const auto& name = asset->nodes[i].name;
    if (name == "sun") {
      node_indices[0] = static_cast<uint32_t>(i);
    } else if (name == "lamp") {
      node_indices[1] = static_cast<uint32_t>(i);
    } else if (name == "spot") {
      node_indices[2] = static_cast<uint32_t>(i);
    } else if (name == "perspective_camera") {
      node_indices[3] = static_cast<uint32_t>(i);
    } else if (name == "orthographic_camera") {
      node_indices[4] = static_cast<uint32_t>(i);
    }
  }
  test::check(
    std::all_of(
      node_indices.begin(),
      node_indices.end(),
      [](uint32_t index) { return index != UINT32_MAX; }
    ),
    "glTF light/camera nodes keep their source topology"
  );

  HIERRO_ASSIGN_OR_RETURN(
    auto disabled,
    hierro::instantiate_gltf(scene, *asset, entt::null, false, false, false)
  );
  auto& registry = scene.registry();
  test::check(
    registry.view<hierro::DirectionalLight>().empty() && registry.view<hierro::PointLight>().empty()
      && registry.view<hierro::SpotLight>().empty() && registry.view<hierro::Camera>().empty(),
    "SceneRoot-style spawn flags suppress imported lights and cameras"
  );
  scene.despawn_recursive(disabled.root);

  HIERRO_ASSIGN_OR_RETURN(auto first, hierro::instantiate_gltf(scene, *asset));
  HIERRO_ASSIGN_OR_RETURN(auto second, hierro::instantiate_gltf(scene, *asset));
  const auto sun = node_indices[0];
  const auto lamp = node_indices[1];
  const auto spot = node_indices[2];
  const auto perspective = node_indices[3];
  const auto orthographic = node_indices[4];
  test::check(
    first.nodes[sun] != entt::null && second.nodes[sun] != entt::null
      && first.nodes[sun] != second.nodes[sun] && first.nodes[lamp] != second.nodes[lamp]
      && first.nodes[spot] != second.nodes[spot]
      && first.nodes[perspective] != second.nodes[perspective]
      && first.nodes[orthographic] != second.nodes[orthographic],
    "shared glTF blueprints instantiate independent light and camera entities"
  );
  test::check(
    registry.all_of<hierro::DirectionalLight>(first.nodes[sun])
      && registry.all_of<hierro::PointLight>(first.nodes[lamp])
      && registry.all_of<hierro::SpotLight>(first.nodes[spot])
      && registry.all_of<hierro::Camera>(first.nodes[perspective])
      && registry.all_of<hierro::Camera>(first.nodes[orthographic])
      && registry.all_of<hierro::DirectionalLight>(second.nodes[sun]),
    "instances mount all imported punctual lights and cameras"
  );

  const auto& sun_light = registry.get<hierro::DirectionalLight>(first.nodes[sun]);
  const auto& lamp_light = registry.get<hierro::PointLight>(first.nodes[lamp]);
  const auto& spot_light = registry.get<hierro::SpotLight>(first.nodes[spot]);
  const auto& perspective_camera = registry.get<hierro::Camera>(first.nodes[perspective]);
  const auto& orthographic_camera = registry.get<hierro::Camera>(first.nodes[orthographic]);
  test::check(
    std::abs(sun_light.intensity - 2.f) < 0.001f
      && glm::length(sun_light.color - glm::vec3(1.f, 0.9f, 0.8f)) < 0.001f,
    "directional glTF light imports color and intensity"
  );
  test::check(
    std::abs(lamp_light.intensity - 50.f) < 0.001f && lamp_light.range >= 5.f
      && lamp_light.range <= 100.f,
    "point glTF light imports a sane fallback range"
  );
  test::check(
    std::abs(spot_light.range - 12.f) < 0.001f
      && std::abs(spot_light.inner_cone_deg - glm::degrees(0.3f)) < 0.01f
      && std::abs(spot_light.outer_cone_deg - glm::degrees(0.6f)) < 0.01f,
    "spot glTF light imports range and cone angles"
  );
  test::check(
    perspective_camera.projection == hierro::CameraProjection::Perspective
      && std::abs(perspective_camera.fov_y_deg - glm::degrees(1.f)) < 0.01f
      && std::abs(perspective_camera.near_plane - 0.1f) < 0.001f
      && std::abs(perspective_camera.far_plane - 30.f) < 0.001f && !perspective_camera.active,
    "perspective glTF camera imports projection and stays inactive by default"
  );
  test::check(
    orthographic_camera.projection == hierro::CameraProjection::Orthographic
      && std::abs(orthographic_camera.ortho_height - 6.f) < 0.001f
      && std::abs(orthographic_camera.near_plane - 0.2f) < 0.001f
      && std::abs(orthographic_camera.far_plane - 100.f) < 0.001f && !orthographic_camera.active,
    "orthographic glTF camera imports projection and stays inactive by default"
  );

  scene.registry().emplace<hierro::Camera>(create_entity(scene, "active_camera"));
  HIERRO_ASSIGN_OR_RETURN(auto resources, scene.require_resource<hierro::RenderDevice>());
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources->resources(), 1.f));
  const auto& frame_lights = scene.registry().ctx().get<hierro::FrameLights>();
  test::check(
    glm::length(frame_lights.directional_dir - glm::vec3(-1.f, 0.f, 0.f)) < 0.001f,
    "directional glTF light follows its node's world -Z direction"
  );

  scene.despawn_recursive(first.root);
  test::check(
    registry.valid(second.root) && registry.all_of<hierro::DirectionalLight>(second.nodes[sun])
      && registry.all_of<hierro::Camera>(second.nodes[orthographic]),
    "destroying one glTF instance leaves the other lights and cameras intact"
  );

  HIERRO_ASSIGN_OR_RETURN(
    auto activated,
    hierro::instantiate_gltf(scene, *asset, entt::null, true, true, true)
  );
  test::check(
    registry.get<hierro::Camera>(activated.nodes[perspective]).active
      && registry.get<hierro::Camera>(activated.nodes[orthographic]).active,
    "activate_cameras opts imported cameras into the render loop"
  );
  scene.despawn_recursive(activated.root);
  scene.despawn_recursive(second.root);

  std::error_code error;
  std::filesystem::remove(path, error);
  return hierro::Ok();
}

hierro::Status run_handle_first_materials() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  hierro::World scene;
  scene.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  auto* render = scene.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("handle-first material test requires RenderDevice");
  }
  auto& resources = render->resources();
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    make_mesh_asset(scene, resources, "handle_material_triangle", make_triangle())
  );

  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().emplace<hierro::DirectionalLight>(create_entity(scene, "light"));

  constexpr std::array<uint8_t, 4> red { 255, 0, 0, 255 };
  constexpr std::array<uint8_t, 4> blue { 0, 0, 255, 255 };
  HIERRO_ASSIGN_OR_RETURN(
    auto red_asset,
    hierro::add_texture(
      scene,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, red.data() }
    )
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto blue_asset,
    hierro::add_texture(
      scene,
      hierro::TextureDesc { 1, 1, hierro::Format::eR8G8B8A8Unorm, blue.data() }
    )
  );
  const auto red_handle = hierro::resolve_texture_handle(scene, red_asset);
  const auto blue_handle = hierro::resolve_texture_handle(scene, blue_asset);
  auto* red_texture = resources.get(red_handle);
  auto* blue_texture = resources.get(blue_handle);
  test::check(
    red_texture && blue_texture && red_handle != blue_handle,
    "add_texture creates distinct TextureAsset handles with live GPU textures"
  );
  if (!red_texture || !blue_texture) {
    return hierro::Ok();
  }
  HIERRO_ASSIGN_OR_RETURN(const auto red_sampled, red_texture->handles());
  HIERRO_ASSIGN_OR_RETURN(const auto blue_sampled, blue_texture->handles());

  auto& texture_assets = scene.ensure_resource<hierro::Assets<hierro::TextureAsset>>();
  const auto material_asset = texture_assets.reserve();
  auto& materials = scene.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.albedo_texture = material_asset;
  material.metallic_roughness_texture = material_asset;
  material.normal_texture = material_asset;
  const auto material_handle = materials.add(material);
  scene.registry().emplace<hierro::MeshRenderer>(
    create_entity(scene, "loading_material"),
    hierro::MeshRenderer { mesh, material_handle, true }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const auto check_sampled =
    [&](const hierro::SampledImage& sampled, const hierro::TextureHandles& expected) {
      return sampled.image == expected.texture && sampled.sampler == expected.sampler;
    };
  const auto empty = hierro::SampledImage {};
  {
    const auto& draw = scene.registry().ctx().get<hierro::FrameDraws>().items.front();
    test::check(
      draw.albedo.image == empty.image && draw.metallic_roughness.image == empty.image
        && draw.normal_map.image == empty.image,
      "StandardMaterial Handle<TextureAsset> falls back safely while loading"
    );
  }

  test::check(
    texture_assets.set(
      material_asset,
      hierro::TextureAsset { red_handle, 1, 1, hierro::Format::eR8G8B8A8Unorm, {} }
    ),
    "TextureAsset completes into the reserved StandardMaterial handle"
  );
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  {
    const auto& draw = scene.registry().ctx().get<hierro::FrameDraws>().items.front();
    test::check(
      check_sampled(draw.albedo, red_sampled) && check_sampled(draw.metallic_roughness, red_sampled)
        && check_sampled(draw.normal_map, red_sampled),
      "StandardMaterial extraction resolves every loaded TextureAsset"
    );
  }

  test::check(
    texture_assets.set(
      material_asset,
      hierro::TextureAsset { blue_handle, 1, 1, hierro::Format::eR8G8B8A8Unorm, {} }
    ),
    "TextureAsset hot reload replaces the underlying GPU handle"
  );
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  {
    const auto& draw = scene.registry().ctx().get<hierro::FrameDraws>().items.front();
    test::check(
      check_sampled(draw.albedo, blue_sampled)
        && check_sampled(draw.metallic_roughness, blue_sampled)
        && check_sampled(draw.normal_map, blue_sampled),
      "StandardMaterial extraction picks up hot-reloaded TextureAsset handles automatically"
    );
  }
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
  HIERRO_RETURN_IF_ERROR(app.update());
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

hierro::Status run_local_lights_and_alpha_modes() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  hierro::World scene;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    make_mesh_asset(scene, resources, "local_light_mesh", make_triangle())
  );
  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };

  for (uint32_t i = 0; i < 32; ++i) {
    const auto light = create_entity(scene, "point_" + std::to_string(i));
    scene.registry().get<hierro::Transform>(light).position = {
      float(i % 4) * 0.1f,
      float(i / 4) * 0.1f,
      0.f,
    };
    scene.registry().emplace<hierro::PointLight>(
      light,
      hierro::PointLight { .color = { 1.f, 0.5f, 0.2f }, .intensity = 4.f, .range = 6.f }
    );
  }
  const auto spot = create_entity(scene, "spot");
  scene.registry().get<hierro::Transform>(spot) =
    hierro::Transform::looking_at({ 0.f, 0.f, 1.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f });
  scene.registry().emplace<hierro::SpotLight>(
    spot,
    hierro::SpotLight {
      .color = { 0.8f, 0.9f, 1.f },
      .intensity = 20.f,
      .range = 9.f,
      .inner_cone_deg = 30.f,
      .outer_cone_deg = 60.f,
    }
  );

  auto& materials = scene.registry().ctx().emplace<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial glass;
  glass.base_color = { 0.2f, 0.5f, 0.9f, 0.35f };
  glass.alpha_mode = hierro::AlphaMode::Blend;
  const auto material = materials.add(glass);
  const auto panel = create_entity(scene, "glass");
  scene.registry().emplace<hierro::MeshRenderer>(
    panel,
    hierro::MeshRenderer { mesh, material, true }
  );

  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const auto& lights = scene.registry().ctx().get<hierro::FrameLights>();
  test::check(
    lights.local_lights.size() == 33,
    "extract keeps more than eight Point/Spot local lights"
  );
  test::check(
    lights.local_lights.size() == 33 && lights.local_lights[0].type_outer_pad.x == 0.f,
    "PointLight extracts as a local point light"
  );
  const auto& spot_data = lights.local_lights.back();
  const float inner = std::cos(glm::radians(30.f));
  const float outer = std::cos(glm::radians(60.f));
  test::check(
    spot_data.type_outer_pad.x == 1.f && std::abs(spot_data.direction_inner.z + 1.f) < 0.001f,
    "SpotLight extracts its world-space forward direction"
  );
  test::check(
    std::abs(spot_data.direction_inner.w - inner) < 0.001f
      && std::abs(spot_data.type_outer_pad.y - outer) < 0.001f,
    "SpotLight extracts inner/outer cone cosines"
  );

  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  test::check(
    draws.items.size() == 1 && draws.items.front().alpha_mode == hierro::AlphaMode::Blend,
    "extract preserves AlphaMode::Blend on a draw"
  );
  return hierro::Ok();
}

hierro::Status run_alpha_cutoff_extract() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 16, 16 }));
  hierro::World scene;
  auto& resources = renderer->resources();
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    make_mesh_asset(scene, resources, "alpha_cutoff_mesh", make_triangle())
  );
  auto& materials = scene.registry().ctx().emplace<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial material;
  material.alpha_cutoff = 0.35f;
  const auto material_handle = materials.add(material);
  const auto camera = create_entity(scene, "camera");
  scene.registry().emplace<hierro::Camera>(camera);
  scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  const auto entity = create_entity(scene, "masked");
  scene.registry().emplace<hierro::MeshRenderer>(
    entity,
    hierro::MeshRenderer { mesh, material_handle, true }
  );
  HIERRO_RETURN_IF_ERROR(hierro::extract_scene(scene.registry(), resources, 1.f));
  const auto& draws = scene.registry().ctx().get<hierro::FrameDraws>();
  test::check(
    draws.items.size() == 1 && draws.items.front().alpha_cutoff == 0.35f
      && draws.items.front().alpha_mode == hierro::AlphaMode::Mask,
    "extract copies StandardMaterial alpha cutoff and infers Mask"
  );
  return hierro::Ok();
}

struct AovConsumerPlugin final: hierro::Plugin {
  std::string_view name() const override {
    return "aov_consumer";
  }

  hierro::Status build(hierro::App& app) override {
    auto& request = app.world().ensure_resource<hierro::SceneAovRequest>();
    request.albedo = true;
    request.normal = true;
    return hierro::Ok();
  }
};

struct AovProducerPlugin final: hierro::Plugin {
  int* responses = nullptr;

  explicit AovProducerPlugin(int* responses_) : responses(responses_) {}

  std::string_view name() const override {
    return "aov_producer";
  }

  hierro::Status build(hierro::App&) override {
    return hierro::Ok();
  }

  hierro::Status finish(hierro::App& app) override {
    const auto* request = app.world().try_resource<hierro::SceneAovRequest>();
    if (!request || (!request->albedo && !request->normal)) {
      return hierro::Ok();
    }
    auto& targets = app.world().ensure_resource<hierro::SceneAovTargets>();
    if (request->albedo) {
      targets.albedo = hierro::ImageId { 101 };
    }
    if (request->normal) {
      targets.normal = hierro::ImageId { 102 };
    }
    ++*this->responses;
    return hierro::Ok();
  }
};

hierro::Status run_scene_aov_cross_plugin_contract() {
  test::check(
    AovConsumerPlugin {}.requires_plugins().empty()
      && AovProducerPlugin { nullptr }.requires_plugins().empty(),
    "AOV consumer and producer do not declare requires_plugins dependencies"
  );
  bool all_orders_resolved = true;
  bool all_orders_published = true;
  for (int order = 0; order < 2; ++order) {
    int responses = 0;
    hierro::App app;
    if (order == 0) {
      app.add_plugin<AovConsumerPlugin>();
      app.add_plugin<AovProducerPlugin>(&responses);
    } else {
      app.add_plugin<AovProducerPlugin>(&responses);
      app.add_plugin<AovConsumerPlugin>();
    }
    HIERRO_RETURN_IF_ERROR(app.finish());
    const auto* request = app.world().try_resource<hierro::SceneAovRequest>();
    const auto* targets = app.world().try_resource<hierro::SceneAovTargets>();
    all_orders_resolved = all_orders_resolved && request && request->albedo && request->normal;
    all_orders_published = all_orders_published && responses == 1 && targets
      && targets->albedo == hierro::ImageId { 101 }
      && targets->normal == hierro::ImageId { 102 };
  }
  test::check(
    all_orders_resolved,
    "AOV consumer build request is visible regardless of registration order"
  );
  test::check(
    all_orders_published,
    "AOV producer finish responds to SceneAovRequest and publishes SceneAovTargets"
  );
  return hierro::Ok();
}

} // namespace

int suite_scene_extract() {
  HIERRO_EXIT_IF_ERROR(run_assets());
  HIERRO_EXIT_IF_ERROR(run_hierarchy_and_cycle());
  HIERRO_EXIT_IF_ERROR(run_free_camera());
  HIERRO_EXIT_IF_ERROR(run_orbit_camera());
  HIERRO_EXIT_IF_ERROR(run_transform_plugin());
  HIERRO_EXIT_IF_ERROR(run_orthographic_camera());
  HIERRO_EXIT_IF_ERROR(run_billboards());
  HIERRO_EXIT_IF_ERROR(run_procedural_meshes());
  HIERRO_EXIT_IF_ERROR(run_incremental_transform());
  HIERRO_EXIT_IF_ERROR(run_visibility());
  HIERRO_EXIT_IF_ERROR(run_extract_revision_cache());
  HIERRO_EXIT_IF_ERROR(run_render_layers());
  HIERRO_EXIT_IF_ERROR(run_extract_filtering());
  HIERRO_EXIT_IF_ERROR(run_end_to_end());
  HIERRO_EXIT_IF_ERROR(run_gltf_import());
  HIERRO_EXIT_IF_ERROR(run_glb_embedded_textures());
  HIERRO_EXIT_IF_ERROR(run_decoupled_extract());
  HIERRO_EXIT_IF_ERROR(run_handle_first_materials());
  HIERRO_EXIT_IF_ERROR(run_gltf_lights_and_cameras());
  HIERRO_EXIT_IF_ERROR(run_async_gltf_loading());
  HIERRO_EXIT_IF_ERROR(run_local_lights_and_alpha_modes());
  HIERRO_EXIT_IF_ERROR(run_alpha_cutoff_extract());
  HIERRO_EXIT_IF_ERROR(run_secondary_cameras());
  HIERRO_EXIT_IF_ERROR(run_scene_aov_cross_plugin_contract());
  return 0;
}
