#include "scene_test_support.hpp"
#include "hierro/scene/picking/picking_plugin.hpp"

namespace {

entt::entity spawn_cube(
  hierro::World& world,
  hierro::Handle<hierro::MeshAsset> mesh,
  glm::vec3 position,
  hierro::RenderLayers layers = hierro::RenderLayers::layer(0)
) {
  return world.spawn(
    hierro::Transform { .position = position },
    hierro::MeshRenderer { mesh, {}, true },
    layers
  );
}

hierro::Status materialize_cube(hierro::World& world, entt::entity& entity) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("materialize_cube requires RenderDevice");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    hierro::add_mesh(world, hierro::MeshData::cube(), "highlight_cube")
  );
  entity = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  return hierro::Ok();
}

hierro::Status run_screen_ray() {
  hierro::Camera perspective;
  auto projection = perspective.projection_matrix(1.f);
  hierro::FrameCamera camera;
  camera.view = glm::lookAt(glm::vec3(0.f, 0.f, 5.f), glm::vec3(0.f), glm::vec3(0.f, 1.f, 0.f));
  camera.proj = projection;
  camera.proj_unjittered = projection;
  camera.view_proj_unjittered = projection * camera.view;
  camera.valid = true;
  const auto ray = hierro::screen_point_to_ray(camera, { 32.f, 32.f }, { 64, 64 });
  test::check(
    glm::length(ray.direction - glm::vec3(0.f, 0.f, -1.f)) < 0.001f,
    "screen_point_to_ray maps the screen center to the camera forward ray"
  );
  return hierro::Ok();
}

hierro::Status run_picking_gizmo_highlight() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::InputPlugin>();
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 64, 64 });
  const auto color = add_test_color_target(app);
  add_scene_render_plugins(app, color);
  app.add_plugin<hierro::PickingPlugin>();
  app.add_plugin<hierro::Gizmos3dPlugin>();
  entt::entity cube = entt::null;
  app.add_system(hierro::Stage::Startup, [&cube](hierro::World& world) -> hierro::Status {
    HIERRO_RETURN_IF_ERROR(materialize_cube(world, cube));
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    world.ensure_resource<hierro::PickingState>().selected =
      hierro::PickingHit { .entity = cube, .distance = 4.f };
    return hierro::Ok();
  });
  HIERRO_RETURN_IF_ERROR(app.finish());
  HIERRO_RETURN_IF_ERROR(app.update());
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto* gizmos = app.world().try_resource<hierro::Gizmos3d>();
  test::check(
    gizmos && gizmos->vertices.size() == 24,
    "PickingPlugin draws a selected entity AABB through Gizmos3d"
  );
  return hierro::Ok();
}

hierro::Status run_orthographic_ray() {
  const hierro::Camera orthographic = hierro::Camera::orthographic(10.f, -100.f, 100.f);
  hierro::FrameCamera camera;
  camera.view = glm::lookAt(glm::vec3(0.f, 0.f, 5.f), glm::vec3(0.f), glm::vec3(0.f, 1.f, 0.f));
  camera.proj_unjittered = orthographic.projection_matrix(1.f);
  camera.proj = camera.proj_unjittered;
  camera.view_proj_unjittered = camera.proj_unjittered * camera.view;
  camera.valid = true;
  const hierro::Extent2D extent { 64, 64 };
  const auto center = hierro::screen_point_to_ray(camera, { 32.f, 32.f }, extent);
  const auto offset = hierro::screen_point_to_ray(camera, { 8.f, 8.f }, extent);
  test::check(
    glm::length(center.direction - glm::vec3(0.f, 0.f, -1.f)) < 0.001f,
    "orthographic picking center ray follows the camera forward direction"
  );
  test::check(
    glm::dot(center.direction, offset.direction) > 0.9999f
      && std::abs(center.origin.x - offset.origin.x) > 0.001f,
    "orthographic picking rays remain parallel across the screen"
  );
  return hierro::Ok();
}

hierro::Status run_gizmos3d_render() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::ForwardPbrConfig forward_config;
  forward_config.target = color;
  forward_config.samples = hierro::SampleCount::e4;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward_config);
  app.add_plugin<hierro::Gizmos3dPlugin>();
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
    world.spawn(
      hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
      hierro::Camera {}
    );
    hierro::DirectionalLight light;
    light.intensity = 0.f;
    light.cast_shadows = false;
    world.spawn(light);
  });
  app.add_system(hierro::Stage::Update, [](hierro::World& world) {
    auto* gizmos = world.try_resource<hierro::Gizmos3d>();
    if (!gizmos) {
      return;
    }
    gizmos->aabb({ -1.f, -1.f, -1.f }, { 1.f, 1.f, 1.f });
    gizmos->sphere({ 0.f, 0.f, 0.f }, 1.5f, { 0.3f, 1.f, 0.3f, 1.f }, 16);
    gizmos->axes({ 0.f, 0.f, 0.f }, 2.f);
    gizmos->grid({ 0.f, -1.f, 0.f }, 2, 1.f, { 0.7f, 0.7f, 0.7f, 1.f });
  });
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (render) {
    HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
    bool non_black = false;
    for (size_t i = 0; i + 2 < readback.pixels.size(); i += 4) {
      non_black = non_black || readback.pixels[i] != 0 || readback.pixels[i + 1] != 0
        || readback.pixels[i + 2] != 0;
    }
    test::check(non_black, "Gizmos3d renders batched line primitives headlessly");
  }
  return hierro::Ok();
}

hierro::Status run_raycast_scene() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::World world;
  world.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  HIERRO_ASSIGN_OR_RETURN(
    auto mesh,
    hierro::add_mesh(world, hierro::MeshData::cube(), "pick_cube")
  );
  auto& registry = world.registry();
  const auto front = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  const auto back = spawn_cube(world, mesh, { 0.f, 0.f, -2.f });
  hierro::update_world_transforms(registry);

  const hierro::Ray ray { .origin = { 0.f, 0.f, 5.f }, .direction = { 0.f, 0.f, -1.f } };
  auto hit = hierro::raycast_scene(world, ray);
  test::check(hit && hit->entity == front, "raycast_scene picks the nearest cube");
  test::check(
    hit && std::abs(hit->point.z - 0.5f) < 0.001f && hit->normal.z > 0.9f,
    "raycast_scene reports the front-face intersection point and normal"
  );

  registry.get<hierro::MeshRenderer>(front).visible = false;
  const auto inherited_hidden = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  registry.emplace<hierro::InheritedVisibility>(
    inherited_hidden,
    hierro::InheritedVisibility { false }
  );
  const auto disabled = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  registry.emplace<hierro::Pickable>(disabled, hierro::Pickable { false });
  const auto wrong_layer =
    spawn_cube(world, mesh, { 0.f, 0.f, 0.f }, hierro::RenderLayers::layer(1));
  (void)wrong_layer;
  hierro::update_world_transforms(registry);
  hit = hierro::raycast_scene(world, ray, hierro::RenderLayers::layer(0));
  test::check(
    hit && hit->entity == back,
    "raycast_scene skips hidden, disabled and nonmatching-layer entities"
  );
  test::check(
    std::abs(hit->distance - 6.5f) < 0.001f,
    "raycast_scene reports the nearest accepted mesh distance"
  );
  return hierro::Ok();
}

hierro::Status run_pointer_event_bubbling() {
  hierro::World world;
  const auto parent = world.spawn();
  const auto child = world.spawn();
  world.set_parent(child, parent);

  std::vector<std::string> events;
  hierro::PointerHit last_hit {};
  hierro::MouseButton last_button = hierro::MouseButton::Other;
  const auto observe_pair =
    [&](auto tag, std::string_view child_label, std::string_view parent_label) {
      using Event = std::decay_t<decltype(tag)>;
      const std::string child_name(child_label);
      const std::string parent_name(parent_label);
      world.observe_entity<Event>(child, [&, child_name](hierro::World&, const Event& event) {
        events.push_back(child_name);
        if constexpr (requires { event.hit; }) {
          last_hit = event.hit;
        }
        if constexpr (requires { event.button; }) {
          last_button = event.button;
        }
      });
      world.observe_entity<Event>(parent, [&, parent_name](hierro::World&, const Event&) {
        events.push_back(parent_name);
      });
    };
  observe_pair(hierro::PointerEnter {}, "child_enter", "parent_enter");
  observe_pair(hierro::PointerLeave {}, "child_leave", "parent_leave");
  observe_pair(hierro::PointerDown {}, "child_down", "parent_down");
  observe_pair(hierro::PointerUp {}, "child_up", "parent_up");
  observe_pair(hierro::PointerClick {}, "child_click", "parent_click");

  const hierro::PickingHit child_hit {
    child,
    { 1.f, 2.f, 3.f },
    { 0.f, 1.f, 0.f },
    4.5f,
  };
  const hierro::PickingHit parent_hit {
    parent,
    { 4.f, 5.f, 6.f },
    { 1.f, 0.f, 0.f },
    9.f,
  };

  hierro::apply_picking_frame(world, child_hit, { 100.f, 50.f }, false, false);
  test::check(
    events == std::vector<std::string> { "child_enter", "parent_enter" }
      && last_hit.screen_position == glm::vec2(100.f, 50.f) && last_hit.world_position.has_value()
      && *last_hit.world_position == child_hit.point && last_hit.world_normal.has_value()
      && *last_hit.world_normal == child_hit.normal && std::abs(last_hit.distance - 4.5f) < 0.001f,
    "PointerEnter bubbles from picked child to parent with world hit data"
  );

  events.clear();
  hierro::apply_picking_frame(world, parent_hit, { 110.f, 60.f }, false, false);
  test::check(
    events
      == std::vector<std::string> {
        "child_leave", "parent_leave", "parent_enter",
      },
    "changing the hovered pick emits PointerLeave before PointerEnter"
  );

  hierro::apply_picking_frame(world, child_hit, { 10.f, 20.f }, false, false);
  events.clear();
  hierro::apply_picking_frame(world, child_hit, { 10.f, 20.f }, true, false);
  const auto* picked_events = world.try_resource<hierro::Events<hierro::EntityPickedEvent>>();
  test::check(
    events == std::vector<std::string> { "child_down", "parent_down" }
      && last_button == hierro::MouseButton::Left && picked_events
      && picked_events->current().size() == 1
      && picked_events->current().front().hit.entity == child,
    "PointerDown bubbles and emits EntityPickedEvent on press"
  );

  events.clear();
  hierro::apply_picking_frame(world, child_hit, { 10.f, 20.f }, false, true);
  const auto& picking_state = world.resource<hierro::PickingState>();
  test::check(
    events
      == std::vector<std::string> {
        "child_up", "parent_up", "child_click", "parent_click",
      }
      && !picking_state.pressed.has_value() && picking_state.selected
      && picking_state.selected->entity == child,
    "PointerUp and PointerClick bubble when release matches the pressed entity"
  );

  events.clear();
  hierro::apply_picking_frame(world, child_hit, { 10.f, 20.f }, true, false);
  events.clear();
  hierro::apply_picking_frame(world, parent_hit, { 30.f, 40.f }, false, true);
  test::check(
    events
      == std::vector<std::string> {
        "child_leave", "parent_leave", "parent_enter", "child_up", "parent_up",
      }
      && !picking_state.pressed.has_value(),
    "press and release on different entities emits PointerUp without PointerClick"
  );

  events.clear();
  hierro::apply_picking_frame(world, std::nullopt, { 0.f, 0.f }, false, false);
  test::check(
    events == std::vector<std::string> { "parent_leave" }
      && !world.resource<hierro::PickingState>().hovered.has_value(),
    "apply_picking_frame clears hover and emits PointerLeave when hit is absent"
  );

  hierro::World stop_world;
  const auto stop_parent = stop_world.spawn();
  const auto stop_child = stop_world.spawn();
  stop_world.set_parent(stop_child, stop_parent);
  int child_clicks = 0;
  int parent_clicks = 0;
  stop_world.observe_entity<hierro::PointerClick>(
    stop_child,
    [&](hierro::World&, hierro::Trigger<hierro::PointerClick>& ctx) {
      ++child_clicks;
      ctx.stop_propagation();
    }
  );
  stop_world.observe_entity<hierro::PointerClick>(
    stop_parent,
    [&](hierro::World&, const hierro::PointerClick&) { ++parent_clicks; }
  );
  const hierro::PickingHit stop_hit {
    stop_child,
    { 0.f, 0.f, 0.f },
    { 0.f, 1.f, 0.f },
    1.f,
  };
  hierro::apply_picking_frame(stop_world, stop_hit, { 0.f, 0.f }, false, false);
  hierro::apply_picking_frame(stop_world, stop_hit, { 0.f, 0.f }, true, false);
  hierro::apply_picking_frame(stop_world, stop_hit, { 0.f, 0.f }, false, true);
  test::check(
    child_clicks == 1 && parent_clicks == 0,
    "stop_propagation prevents parent entities from receiving PointerClick"
  );

  hierro::World despawn_world;
  const auto despawn_child = despawn_world.spawn();
  int ups = 0;
  int clicks_after_despawn = 0;
  bool pressed_cleared_in_up = false;
  despawn_world.observe_entity<hierro::PointerUp>(
    despawn_child,
    [&](hierro::World& target, const hierro::PointerUp&) {
      ++ups;
      pressed_cleared_in_up = !target.resource<hierro::PickingState>().pressed.has_value();
      target.despawn(despawn_child);
    }
  );
  despawn_world.observe<hierro::PointerClick>(
    [&](hierro::World&, const hierro::PointerClick&) { ++clicks_after_despawn; }
  );
  const hierro::PickingHit despawn_hit {
    despawn_child,
    { 0.f, 0.f, 0.f },
    { 0.f, 1.f, 0.f },
    1.f,
  };
  hierro::apply_picking_frame(despawn_world, despawn_hit, { 0.f, 0.f }, false, false);
  hierro::apply_picking_frame(despawn_world, despawn_hit, { 0.f, 0.f }, true, false);
  hierro::apply_picking_frame(despawn_world, despawn_hit, { 0.f, 0.f }, false, true);
  test::check(
    ups == 1 && clicks_after_despawn == 0 && pressed_cleared_in_up
      && !despawn_world.valid(despawn_child),
    "PointerUp observer despawning the target suppresses PointerClick"
  );
  return hierro::Ok();
}

} // namespace

int suite_picking() {
  HIERRO_EXIT_IF_ERROR(run_screen_ray());
  HIERRO_EXIT_IF_ERROR(run_raycast_scene());
  HIERRO_EXIT_IF_ERROR(run_orthographic_ray());
  HIERRO_EXIT_IF_ERROR(run_gizmos3d_render());
  HIERRO_EXIT_IF_ERROR(run_picking_gizmo_highlight());
  HIERRO_EXIT_IF_ERROR(run_pointer_event_bubbling());
  return 0;
}
