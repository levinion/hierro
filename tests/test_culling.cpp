#include "scene_test_support.hpp"
#include "hierro/scene.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"

namespace {

struct FrustumSceneState {
  entt::entity front = entt::null;
};

struct OcclusionSceneState {
  entt::entity plate = entt::null;
  entt::entity hidden = entt::null;
  entt::entity camera = entt::null;
};

struct WallSelfOcclusionState {
  entt::entity camera = entt::null;
  entt::entity wall = entt::null;
};

hierro::Status setup_frustum_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("frustum test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto mesh, hierro::add_mesh(world, hierro::MeshData::cube(), "frustum_cube"));
  auto& state = world.insert_resource<FrustumSceneState>();
  state.front = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -2.f } },
    hierro::MeshRenderer { mesh, {}, true }
  );
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 8.f } },
    hierro::MeshRenderer { mesh, {}, true }
  );
  world.spawn(
    hierro::Transform { .position = { 20.f, 0.f, 0.f } },
    hierro::MeshRenderer { mesh, {}, true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  return hierro::Ok();
}

hierro::Status setup_occlusion_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("occlusion test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto plate_mesh,
    hierro::add_mesh(world, hierro::MeshData::quad(), "occlusion_plate")
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto hidden_mesh,
    hierro::add_mesh(world, hierro::MeshData::cube(), "occlusion_hidden")
  );
  auto& state = world.insert_resource<OcclusionSceneState>();
  state.plate = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 1.f }, .scale = { 20.f, 20.f, 20.f } },
    hierro::MeshRenderer { plate_mesh, {}, true }
  );
  state.hidden = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -2.f } },
    hierro::MeshRenderer { hidden_mesh, {}, true }
  );
  state.camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  return hierro::Ok();
}

hierro::Status setup_wall_self_occlusion_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("wall occlusion test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto wall_mesh, hierro::add_mesh(world, hierro::MeshData::cube(), "wall_self"));
  auto& state = world.insert_resource<WallSelfOcclusionState>();
  state.wall = world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 0.f }, .scale = { 6.f, 6.f, 0.4f } },
    hierro::MeshRenderer { wall_mesh, {}, true }
  );
  state.camera = world.spawn(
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
  HIERRO_RETURN_IF_ERROR(app.update());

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
    HIERRO_RETURN_IF_ERROR(app.update());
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
    HIERRO_RETURN_IF_ERROR(app.update());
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
  const auto& readback = render->get_renderer().occlusion_results();
  test::check(
    readback.generation != 0 && !readback.samples.empty(),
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
    HIERRO_RETURN_IF_ERROR(app.update());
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
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  auto& state = world.resource<OcclusionSceneState>();
  test::check(
    world.resource<hierro::CullingStats>().occlusion_culled >= 1,
    "stale-state setup hides the occluded draw"
  );

  world.registry().get<hierro::Transform>(state.camera) =
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 10.f });
  for (uint32_t frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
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
  HIERRO_RETURN_IF_ERROR(app.update());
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

struct HiZSceneState {
  entt::entity wall = entt::null;
  entt::entity hidden = entt::null;
  entt::entity camera = entt::null;
};

hierro::Status setup_hiz_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("Hi-Z test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto wall_mesh, hierro::add_mesh(world, hierro::MeshData::quad(), "hiz_wall"));
  HIERRO_ASSIGN_OR_RETURN(
    auto hidden_mesh,
    hierro::add_mesh(world, hierro::MeshData::cube(), "hiz_hidden")
  );
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial wall_material;
  wall_material.base_color = { 0.2f, 0.2f, 0.2f, 1.f };
  hierro::StandardMaterial hidden_material;
  hidden_material.base_color = { 0.9f, 0.02f, 0.02f, 1.f };
  hidden_material.emissive = { 1.f, 0.0f, 0.0f };
  const auto wall_material_handle = materials.add(wall_material);
  const auto hidden_material_handle = materials.add(hidden_material);

  auto& state = world.insert_resource<HiZSceneState>();
  state.wall = world.spawn(
    hierro::Transform { .position = { -0.8f, 0.5f, 1.f }, .scale = { 20.f, 20.f, 20.f } },
    hierro::MeshRenderer { wall_mesh, wall_material_handle, true }
  );
  state.hidden = world.spawn(
    hierro::Transform { .position = { -0.8f, 0.5f, -2.f } },
    hierro::MeshRenderer { hidden_mesh, hidden_material_handle, true }
  );
  state.camera = world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  world.spawn(
    hierro::DirectionalLight {
      .direction = { 0.f, 0.f, -1.f },
      .intensity = 0.f,
      .cast_shadows = false,
    }
  );
  return hierro::Ok();
}

hierro::Status run_hiz_culling_two_phase() {
  constexpr uint32_t W = 64, H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = color;
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_plugin<hierro::HiZPlugin>();
  app.add_plugin<hierro::HiZCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_hiz_scene);
  auto& world = app.world();

  for (uint32_t frame = 0; frame < 2; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  const auto* culling = world.try_resource<hierro::scene_internal::GpuCullingState>();
  test::check(culling && culling->active, "Hi-Z culling publishes active indirect draws");
  auto* hiz_render = world.try_resource<hierro::RenderDevice>();
  const auto& hiz_targets = world.resource<hierro::HiZTargets>();
  test::check(
    hiz_render && hiz_targets.levels.size() >= 6
      && hiz_targets.levels[5] != hierro::ImageId{}
      && hiz_targets.prev_levels.size() >= 6
      && hiz_targets.prev_levels[5] != hierro::ImageId{},
    "Hi-Z builds all six pyramid levels"
  );
  const auto& stats = world.resource<hierro::CullingStats>();
  test::check(stats.occlusion_culled >= 1, "two-phase Hi-Z culls the object behind the wall");
  const auto targets = world.resource<hierro::SceneTargets>();
  bool phase2_reads_hiz = false;
  for (const auto& info : hiz_render->graph().pass_infos()) {
    if (info.id != targets.main_phase2_pass) {
      continue;
    }
    for (const auto image : hiz_targets.levels) {
      phase2_reads_hiz = phase2_reads_hiz || std::ranges::contains(info.reads, image);
    }
    for (const auto image : hiz_targets.prev_levels) {
      phase2_reads_hiz = phase2_reads_hiz || std::ranges::contains(info.reads, image);
    }
  }
  test::check(
    !phase2_reads_hiz,
    "main phase-two graphics pass does not read sole-consumer Hi-Z images"
  );

  world.registry().get<hierro::MeshRenderer>(world.resource<HiZSceneState>().wall).visible = false;
  HIERRO_RETURN_IF_ERROR(app.update());
  auto* render = world.try_resource<hierro::RenderDevice>();
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  uint32_t red_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    if (
      readback.pixels[i] > 60 && readback.pixels[i] > readback.pixels[i + 1] + 20
      && readback.pixels[i] > readback.pixels[i + 2] + 20
    ) {
      ++red_pixels;
    }
  }
  test::check(
    red_pixels > 8,
    "phase 2 repaints the newly exposed off-center object in the same frame"
  );
  test::check(
    world.resource<hierro::CullingStats>().occlusion_culled == 0,
    "phase 2 clears the stale occlusion count after the wall moves"
  );
  return hierro::Ok();
}

hierro::Status setup_hiz_large_projection_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("large Hi-Z projection test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto wall_mesh,
    hierro::add_mesh(world, hierro::MeshData::quad(), "hiz_large_wall")
  );
  HIERRO_ASSIGN_OR_RETURN(
    auto hidden_mesh,
    hierro::add_mesh(world, hierro::MeshData::cube(), "hiz_large_hidden")
  );
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial wall_material;
  wall_material.base_color = { 0.15f, 0.15f, 0.15f, 1.f };
  hierro::StandardMaterial hidden_material;
  hidden_material.base_color = { 0.9f, 0.02f, 0.02f, 1.f };
  hidden_material.emissive = { 1.f, 0.f, 0.f };
  const auto wall_material_handle = materials.add(wall_material);
  const auto hidden_material_handle = materials.add(hidden_material);

  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 1.f }, .scale = { 20.f, 20.f, 20.f } },
    hierro::MeshRenderer { wall_mesh, wall_material_handle, true }
  );
  // At 1080p and a 45 degree vertical FOV this projects to about 200x200 px.
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, -2.f }, .scale = { 1.1f, 1.1f, 1.1f } },
    hierro::MeshRenderer { hidden_mesh, hidden_material_handle, true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 5.f }, { 0.f, 0.f, 0.f }),
    hierro::Camera {}
  );
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  world.spawn(
    hierro::DirectionalLight {
      .direction = { 0.f, 0.f, -1.f },
      .intensity = 0.f,
      .cast_shadows = false,
    }
  );
  return hierro::Ok();
}

hierro::Status run_hiz_large_projection_culling() {
  constexpr uint32_t W = 1920;
  constexpr uint32_t H = 1080;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(0.016f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = color;
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_plugin<hierro::HiZPlugin>();
  app.add_plugin<hierro::HiZCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_hiz_large_projection_scene);

  for (uint32_t frame = 0; frame < 3; ++frame) {
    HIERRO_RETURN_IF_ERROR(app.update());
  }
  const auto* culling =
    app.world().try_resource<hierro::scene_internal::GpuCullingState>();
  test::check(culling && culling->active, "large-projection Hi-Z publishes indirect draws");
  test::check(
    app.world().resource<hierro::CullingStats>().occlusion_culled >= 1,
    "Hi-Z culls a 200px occluded object at 1080p instead of abandoning large projections"
  );
  return hierro::Ok();
}

hierro::Status run_culling_topology() {
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::FrustumCullingPlugin>();
    HIERRO_RETURN_IF_ERROR(app.finish());
    test::check(app.has_plugin<hierro::FrustumCullingPlugin>(), "frustum-only topology builds");
  }
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::OcclusionCullingPlugin>();
    HIERRO_RETURN_IF_ERROR(app.finish());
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
    HIERRO_RETURN_IF_ERROR(app.finish());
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
  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(0.016f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { 8, 8 });
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::OcclusionCullingPlugin>();
    app.add_plugin<hierro::HiZPlugin>();
    app.add_plugin<hierro::HiZCullingPlugin>();
    const auto status = app.finish();
    test::check(
      !status && status.error().code == hierro::Code::InvalidArgument
        && status.error().message == "an occlusion culling plugin is already registered",
      "occlusion culling plugins are mutually exclusive"
    );
  }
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
    HIERRO_RETURN_IF_ERROR(app.update());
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

hierro::Status run_bucket_count_helpers() {
  using namespace hierro::scene_internal;
  std::array<GpuCullObject, 5> objects {};
  objects[0].index_count = 3;
  objects[0].bucket = 0;
  objects[0].flags = 2;
  objects[1].index_count = 4;
  objects[1].bucket = 1;
  objects[1].flags = 2;
  objects[2].index_count = 5;
  objects[2].bucket = 2;
  objects[2].flags = 2;
  objects[3].index_count = 0;
  objects[3].bucket = 0;
  objects[3].flags = 2;
  objects[4].index_count = 6;
  objects[4].bucket = 1;
  objects[4].flags = 0;

  const auto counts = count_gpu_cull_buckets(objects, 8192);
  test::check(
    counts.opaque == 1 && counts.mask == 2 && counts.shadow_opaque == 1
      && counts.shadow_mask == 1,
    "GPU culling bucket counts classify eligibility and shadow flags"
  );
  const auto truncated = count_gpu_cull_buckets(objects, 2);
  test::check(
    truncated.opaque == 1 && truncated.mask == 1 && truncated.shadow_opaque == 1
      && truncated.shadow_mask == 1,
    "GPU culling bucket counts respect the max-draw prefix"
  );

  GpuCullingState state;
  state.max_draws = 2;
  state.opaque_count = 5;
  state.mask_count = 0;
  state.shadow_opaque_count = 3;
  state.shadow_mask_count = 2;
  state.fallback_clear_commands = true;
  test::check(
    gpu_cull_batch_limit(state, GpuCullPass::eMainPhase1, false) == 2
      && gpu_cull_batch_limit(state, GpuCullPass::eMainPhase1, true) == 0
      && gpu_cull_batch_limit(state, GpuCullPass::eMainPhase2, false) == 2
      && gpu_cull_batch_limit(state, GpuCullPass::eShadow, true, 0) == 2,
    "GPU culling batch limits clamp counts and preserve empty buckets"
  );
  test::check(
    gpu_cull_clear_limit(state, GpuCullPass::eMainPhase1) == 2
      && gpu_cull_clear_limit(state, GpuCullPass::eShadow, 0) == 2,
    "fallback reset clears only the active bucket capacity"
  );
  state.fallback_clear_commands = false;
  test::check(
    gpu_cull_clear_limit(state, GpuCullPass::eMainPhase1) == 0,
    "native indirect count does not clear fallback command slots"
  );
  return hierro::Ok();
}

} // namespace

int suite_culling() {
  HIERRO_EXIT_IF_ERROR(run_frustum_culling());
  HIERRO_EXIT_IF_ERROR(run_occlusion_culling());
  HIERRO_EXIT_IF_ERROR(run_stale_occlusion_cleanup());
  HIERRO_EXIT_IF_ERROR(run_culling_topology());
  HIERRO_EXIT_IF_ERROR(run_hiz_culling_two_phase());
  HIERRO_EXIT_IF_ERROR(run_hiz_large_projection_culling());
  HIERRO_EXIT_IF_ERROR(run_bucket_count_helpers());
  HIERRO_EXIT_IF_ERROR(run_wall_self_occlusion());
  return 0;
}
