#include "scene_test_support.hpp"
#include "hierro/scene.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"

namespace {

struct IndirectInstanceData {
  alignas(16) glm::vec4 rect {};
  alignas(16) glm::vec4 color {};
};

static_assert(sizeof(IndirectInstanceData) == 32);

struct IndirectInstancePush {
  hierro::GpuAddress instances = 0;
};

hierro::Status run_indirect_count_primitive() {
  constexpr uint32_t W = 16;
  constexpr uint32_t H = 16;

  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ W, H }));
  test::check(
    renderer->supports_multi_draw_indirect()
      || !renderer->supports_draw_indirect_first_instance(),
    "multi-draw and first-instance capability queries are coherent"
  );
  test::check(
    renderer->supports_multi_draw_indirect() || !renderer->supports_draw_indirect_count(),
    "drawIndirectCount requires multi-draw support"
  );

  std::array<IndirectInstanceData, 8> instances {};
  for (auto& entry : instances) {
    entry.rect = { 0.f, 0.f, 1.f, 1.f };
    entry.color = { 1.f, 1.f, 0.f, 1.f }; // yellow fallback if draw_id is wrong
  }
  instances[1] = { { -0.5f, 0.f, 0.38f, 0.8f }, { 0.f, 1.f, 0.f, 1.f } };
  instances[4] = { { 0.5f, 0.f, 0.38f, 0.8f }, { 1.f, 0.f, 0.f, 1.f } };
  instances[2] = { { 0.f, 0.f, 1.f, 1.f }, { 0.f, 0.f, 1.f, 1.f } };
  instances[3] = { { 0.f, 0.f, 1.f, 1.f }, { 1.f, 0.f, 1.f, 1.f } };
  instances[5] = { { 0.f, 0.f, 1.f, 1.f }, { 0.f, 1.f, 1.f, 1.f } };

  hierro::BufferDesc table_desc;
  table_desc.size = instances.size() * sizeof(IndirectInstanceData);
  table_desc.usage = hierro::BufferUsage::eStorage | hierro::BufferUsage::eDeviceAddress;
  table_desc.host_visible = true;
  HIERRO_ASSIGN_OR_RETURN(auto table, hierro::Buffer::create(*renderer, table_desc));
  HIERRO_RETURN_IF_ERROR(table->write(instances.data(), table_desc.size));

  constexpr uint32_t kMaxCommands = 6;
  std::array<hierro::DrawIndirectCommand, kMaxCommands> commands {};
  commands[0] = { 6, 1, 0, 1 };
  commands[1] = { 6, 1, 0, 4 };
  const uint32_t extra_instance = renderer->supports_draw_indirect_count() ? 1u : 0u;
  commands[2] = { 6, extra_instance, 0, 2 };
  commands[3] = { 6, extra_instance, 0, 3 };
  commands[4] = { 6, extra_instance, 0, 5 };
  commands[5] = { 6, extra_instance, 0, 5 };

  hierro::BufferDesc command_desc;
  command_desc.size = commands.size() * sizeof(hierro::DrawIndirectCommand);
  command_desc.usage = hierro::BufferUsage::eIndirect | hierro::BufferUsage::eStorage;
  command_desc.host_visible = true;
  HIERRO_ASSIGN_OR_RETURN(auto command_buffer, hierro::Buffer::create(*renderer, command_desc));
  HIERRO_RETURN_IF_ERROR(
    command_buffer->write(commands.data(), command_desc.size)
  );

  const uint32_t draw_count = 2;
  hierro::BufferDesc count_desc;
  count_desc.size = sizeof(uint32_t);
  count_desc.usage = hierro::BufferUsage::eIndirect | hierro::BufferUsage::eStorage;
  count_desc.host_visible = true;
  HIERRO_ASSIGN_OR_RETURN(auto count_buffer, hierro::Buffer::create(*renderer, count_desc));
  HIERRO_RETURN_IF_ERROR(count_buffer->write(&draw_count, sizeof(draw_count)));

  auto& graph = renderer->graph();
  const auto table_id = graph.add_buffer("indirect.instances", *table);
  const auto command_id = graph.add_buffer("indirect.commands", *command_buffer);
  const auto count_id = graph.add_buffer("indirect.count", *count_buffer);
  auto target = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm, { W, H });
  graph.export_image(target);
  auto& pass = graph.add_pass("indirect_instance_draw")
                 .write_color(
                   hierro::ColorAttachment {
                     target, hierro::LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f },
                   }
                 );
  pass.read_buffer(table_id);
  pass.read_indirect(command_id, count_id);
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/indirect_instance.spv"));
  auto* table_buffer = table.get();
  auto* indirect_buffer = command_buffer.get();
  auto* indirect_count = count_buffer.get();
  pass.on_execute(
    [table_buffer, indirect_buffer, indirect_count, table_id, command_id, count_id](
      hierro::RenderContext& ctx
    ) -> hierro::Status {
      (void)table_id;
      (void)command_id;
      (void)count_id;
      ctx.push_data(IndirectInstancePush { table_buffer->address() });
      ctx.draw_indirect_count(*indirect_buffer, 0, *indirect_count, 0, kMaxCommands);
      return hierro::Ok();
    }
  );
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_ASSIGN_OR_RETURN(auto readback, renderer->readback_image(target));

  const auto pixel = [&](uint32_t x, uint32_t y) -> std::array<uint8_t, 4> {
    const size_t index = (size_t(y) * W + x) * 4;
    return {
      readback.pixels[index + 0],
      readback.pixels[index + 1],
      readback.pixels[index + 2],
      readback.pixels[index + 3],
    };
  };
  const auto left = pixel(3, 8);
  const auto right = pixel(12, 8);
  const auto center = pixel(8, 8);
  test::check(
    left[1] > 200 && left[0] < 50 && left[2] < 50,
    "draw_indirect_count reads draw_id from SV_StartInstanceLocation"
  );
  test::check(
    right[0] > 200 && right[1] < 50 && right[2] < 50,
    "non-contiguous first_instance values resolve distinct draw records"
  );
  test::check(
    center[0] < 20 && center[1] < 20 && center[2] < 20,
    "draw_indirect_count ignores command slots beyond the GPU count"
  );
  bool no_unexpected = true;
  for (uint32_t y = 0; y < H; ++y) {
    for (uint32_t x = 0; x < W; ++x) {
      const auto px = pixel(x, y);
      const bool yellow = px[0] > 200 && px[1] > 200 && px[2] < 50;
      const bool blue = px[2] > 200 && px[0] < 50 && px[1] < 50;
      const bool magenta = px[0] > 200 && px[2] > 200 && px[1] < 50;
      const bool cyan = px[1] > 200 && px[2] > 200 && px[0] < 50;
      if (yellow || blue || magenta || cyan) {
        no_unexpected = false;
      }
    }
  }
  test::check(
    no_unexpected,
    "invalid instance ids and slots beyond the count are not drawn"
  );
  return hierro::Ok();
}

struct GpuDrivenSceneState {
  hierro::ImageId color {};
  std::vector<entt::entity> inside;
  std::vector<entt::entity> outside;
};

hierro::Status setup_gpu_driven_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("gpu-driven test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto cube, hierro::add_mesh(world, hierro::MeshData::cube(), "gpu_cube"));
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial opaque_red;
  opaque_red.base_color = { 1.f, 0.f, 0.f, 1.f };
  opaque_red.emissive = { 1.f, 0.f, 0.f };
  hierro::StandardMaterial mask_blue;
  mask_blue.base_color = { 0.f, 0.f, 1.f, 1.f };
  mask_blue.emissive = { 0.f, 0.f, 1.f };
  mask_blue.alpha_mode = hierro::AlphaMode::Mask;
  mask_blue.alpha_cutoff = 0.5f;
  hierro::StandardMaterial outside_green;
  outside_green.base_color = { 0.f, 1.f, 0.f, 1.f };
  outside_green.emissive = { 0.f, 1.f, 0.f };
  const auto red = materials.add(opaque_red);
  const auto blue = materials.add(mask_blue);
  const auto green = materials.add(outside_green);

  auto& state = world.insert_resource<GpuDrivenSceneState>();
  state.inside.reserve(48);
  state.outside.reserve(16);
  for (uint32_t i = 0; i < 48; ++i) {
    const float x = (float(i % 8) - 3.5f) * 0.55f;
    const float y = (float(i / 8) - 2.5f) * 0.55f;
    const bool masked = (i % 3u) == 0u;
    state.inside.push_back(world.spawn(
      hierro::Transform { .position = { x, y, 0.f }, .scale = { 0.28f, 0.28f, 0.28f } },
      hierro::MeshRenderer { cube, masked ? blue : red, true }
    ));
  }
  for (uint32_t i = 0; i < 16; ++i) {
    state.outside.push_back(world.spawn(
      hierro::Transform {
        .position = { 100.f + float(i) * 3.f, 0.f, 0.f },
        .scale = { 0.25f, 0.25f, 0.25f },
      },
      hierro::MeshRenderer { cube, green, true }
    ));
  }
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 8.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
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

hierro::Status check_gpu_driven_frame(
  hierro::World& world,
  hierro::ImageId color,
  const char* label
) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("gpu-driven test lost RenderDevice");
  }
  HIERRO_ASSIGN_OR_RETURN(auto readback, render->get_renderer().readback_image(color));
  uint32_t red_pixels = 0;
  uint32_t blue_pixels = 0;
  uint32_t green_pixels = 0;
  for (size_t i = 0; i + 3 < readback.pixels.size(); i += 4) {
    const uint8_t r = readback.pixels[i + 0];
    const uint8_t g = readback.pixels[i + 1];
    const uint8_t b = readback.pixels[i + 2];
    if (r > 80 && r > g + 40 && r > b + 40) {
      ++red_pixels;
    }
    if (b > 80 && b > g + 40 && b > r + 40) {
      ++blue_pixels;
    }
    if (g > 80 && g > r + 40 && g > b + 40) {
      ++green_pixels;
    }
  }
  const std::string prefix = label;
  test::check(
    red_pixels > 8 && blue_pixels > 8,
    (prefix + " renders opaque and mask draws through GPU culling").c_str()
  );
  test::check(
    green_pixels == 0,
    (prefix + " frustum-culls out-of-frustum meshes on the GPU").c_str()
  );
  const auto& stats = world.resource<hierro::CullingStats>();
  test::check(stats.gpu_driven_active, (prefix + " reports GPU-driven culling active").c_str());
  test::check(
    stats.gpu_opaque_draws > 0 && stats.gpu_mask_draws > 0
      && stats.gpu_opaque_draws + stats.gpu_mask_draws <= 48,
    (prefix + " compacts dense opaque/mask command buffers").c_str()
  );
  test::check(
    stats.mdi_draw_calls > 0 && stats.mdi_draw_calls <= 2,
    (prefix + " issues single-batch multi-draw indirect calls").c_str()
  );
  return hierro::Ok();
}

hierro::Status run_forward_gpu_driven() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_gpu_driven_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  world.resource<GpuDrivenSceneState>().color = color;
  HIERRO_RETURN_IF_ERROR(check_gpu_driven_frame(world, color, "GPU-driven forward PBR"));

  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("gpu-driven test lost RenderDevice");
  }
  const uint64_t table_serial = world.resource<hierro::scene_internal::GpuSceneDrawTable>()
                                  .items.frame_serial;
  const uint64_t objects_serial =
    world.resource<hierro::scene_internal::GpuCullingState>().objects_frame_serial;
  HIERRO_RETURN_IF_ERROR(render->get_renderer().render_frame());
  const uint64_t table_serial_1 = world.resource<hierro::scene_internal::GpuSceneDrawTable>()
                                    .items.frame_serial;
  const uint64_t objects_serial_1 =
    world.resource<hierro::scene_internal::GpuCullingState>().objects_frame_serial;
  HIERRO_RETURN_IF_ERROR(render->get_renderer().render_frame());
  const uint64_t table_serial_2 = world.resource<hierro::scene_internal::GpuSceneDrawTable>()
                                    .items.frame_serial;
  const uint64_t objects_serial_2 =
    world.resource<hierro::scene_internal::GpuCullingState>().objects_frame_serial;
  test::check(
    table_serial_1 != table_serial && table_serial_2 != table_serial_1,
    "GPU scene draw transient addresses refresh on every render_frame"
  );
  test::check(
    objects_serial_1 != objects_serial && objects_serial_2 != objects_serial_1,
    "GPU culling object transient addresses refresh on every render_frame"
  );
  HIERRO_RETURN_IF_ERROR(check_gpu_driven_frame(world, color, "GPU-driven forward PBR repeated frames"));
  return hierro::Ok();
}

hierro::Status run_deferred_gpu_driven() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::DeferredPbrConfig deferred;
  deferred.target = color;
  deferred.hdr_target = false;
  app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_gpu_driven_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  world.resource<GpuDrivenSceneState>().color = color;
  return check_gpu_driven_frame(world, color, "GPU-driven deferred PBR");
}

hierro::Status run_shadow_culling_stats() {
  constexpr uint32_t W = 64;
  constexpr uint32_t H = 64;
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
  app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
  const auto color = add_test_color_target(app);
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  hierro::CascadedShadowConfig shadow_config;
  shadow_config.cascade_count = 2;
  shadow_config.resolution = 256;
  app.add_plugin<hierro::CascadedShadowPlugin>(shadow_config);
  hierro::ForwardPbrConfig forward;
  forward.target = color;
  forward.hdr_target = false;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward);
  app.add_plugin<hierro::FrustumCullingPlugin>();
  app.add_system(hierro::Stage::Startup, setup_gpu_driven_scene);
  HIERRO_RETURN_IF_ERROR(app.update());
  auto& world = app.world();
  world.resource<GpuDrivenSceneState>().color = color;
  world.registry().view<hierro::DirectionalLight>().each(
    [](hierro::DirectionalLight& light) {
      light.cast_shadows = true;
      light.intensity = 1.f;
    }
  );
  HIERRO_RETURN_IF_ERROR(app.update());
  const auto* culling = world.try_resource<hierro::scene_internal::GpuCullingState>();
  test::check(
    culling && culling->shadow_cascade_count >= 2,
    "shadow GPU culling passes are registered for every active cascade"
  );
  const auto& stats = world.resource<hierro::CullingStats>();
  test::check(
    stats.gpu_opaque_draws > 0 && stats.gpu_mask_draws > 0
      && stats.gpu_opaque_draws + stats.gpu_mask_draws <= 48,
    "shadow cascade culling does not inflate main-view draw stats"
  );
  return hierro::Ok();
}

struct OpaqueOnlyState {
  hierro::ImageId color {};
};

hierro::Status setup_opaque_only_scene(hierro::World& world, bool cast_shadows) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("opaque-only test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto cube, hierro::add_mesh(world, hierro::MeshData::cube(), "opaque_only"));
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial opaque;
  opaque.base_color = { 1.f, 0.f, 0.f, 1.f };
  opaque.emissive = { 1.f, 0.f, 0.f };
  const auto material = materials.add(opaque);
  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 0.f }, .scale = { 0.5f, 0.5f, 0.5f } },
    hierro::MeshRenderer { cube, material, true }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 0.f, 6.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {}
  );
  world.resource<hierro::Environment>().ambient_intensity = 0.f;
  world.spawn(
    hierro::DirectionalLight {
      .direction = { 0.f, 0.f, -1.f },
      .intensity = 1.f,
      .cast_shadows = cast_shadows,
    }
  );
  return hierro::Ok();
}

hierro::Status run_zero_bucket_skip() {
  constexpr uint32_t W = 32;
  constexpr uint32_t H = 32;

  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
    const auto color = add_test_color_target(app);
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    hierro::ForwardPbrConfig forward;
    forward.target = color;
    forward.hdr_target = false;
    app.add_plugin<hierro::ForwardPbrPlugin>(forward);
    app.add_plugin<hierro::FrustumCullingPlugin>();
    app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
      return setup_opaque_only_scene(world, false);
    });
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto* culling =
      app.world().try_resource<hierro::scene_internal::GpuCullingState>();
    const auto& stats = app.world().resource<hierro::CullingStats>();
    test::check(
      culling && culling->opaque_count == 1 && culling->mask_count == 0
        && culling->shadow_mask_count == 0 && stats.mdi_draw_calls == 1,
      "forward GPU-driven drawing records no empty mask batch"
    );
  }

  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
    const auto color = add_test_color_target(app);
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    hierro::CascadedShadowConfig shadow_config;
    shadow_config.cascade_count = 2;
    shadow_config.resolution = 128;
    app.add_plugin<hierro::CascadedShadowPlugin>(shadow_config);
    hierro::ForwardPbrConfig forward;
    forward.target = color;
    forward.hdr_target = false;
    app.add_plugin<hierro::ForwardPbrPlugin>(forward);
    app.add_plugin<hierro::FrustumCullingPlugin>();
    app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
      return setup_opaque_only_scene(world, true);
    });
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto* culling =
      app.world().try_resource<hierro::scene_internal::GpuCullingState>();
    const auto& stats = app.world().resource<hierro::CullingStats>();
    test::check(
      culling && culling->shadow_cascade_count == 2
        && culling->shadow_opaque_count == 1 && culling->shadow_mask_count == 0
        && stats.mdi_draw_calls == 3,
      "shadow GPU-driven drawing records only each cascade's non-empty batch"
    );
  }

  {
    hierro::App app;
    app.add_plugin<hierro::TimePlugin>(1.f / 60.f);
    app.add_plugin<hierro::RenderPlugin>(hierro::RenderConfig { W, H });
    const auto color = add_test_color_target(app);
    app.add_plugin<hierro::ScenePlugin>();
    app.add_plugin<hierro::TransformPlugin>();
    hierro::DeferredPbrConfig deferred;
    deferred.target = color;
    deferred.hdr_target = false;
    app.add_plugin<hierro::DeferredPbrPlugin>(deferred);
    app.add_plugin<hierro::FrustumCullingPlugin>();
    app.add_system(hierro::Stage::Startup, [](hierro::World& world) {
      return setup_opaque_only_scene(world, false);
    });
    HIERRO_RETURN_IF_ERROR(app.update());
    const auto* culling =
      app.world().try_resource<hierro::scene_internal::GpuCullingState>();
    const auto& stats = app.world().resource<hierro::CullingStats>();
    test::check(
      culling && culling->opaque_count == 1 && culling->mask_count == 0
        && stats.mdi_draw_calls == 1,
      "deferred GPU-driven drawing records no empty mask batch"
    );
  }
  return hierro::Ok();
}

} // namespace

int suite_gpu_driven() {
  HIERRO_EXIT_IF_ERROR(run_indirect_count_primitive());
  HIERRO_EXIT_IF_ERROR(run_forward_gpu_driven());
  HIERRO_EXIT_IF_ERROR(run_deferred_gpu_driven());
  HIERRO_EXIT_IF_ERROR(run_shadow_culling_stats());
  HIERRO_EXIT_IF_ERROR(run_zero_bucket_skip());
  return 0;
}
