#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_device.hpp"
#include "hierro/render/app/render_targets.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>

namespace hierro::scene_internal {
namespace {
  constexpr uint32_t kCullLocalSize = 64;
  constexpr uint32_t kStatsWords = 16;

  struct alignas(16) GpuCullUbo {
    glm::mat4 view_proj { 1.f };
    std::array<glm::vec4, 6> frustum_planes {};
    glm::vec4 screen { 1.f, 1.f, 1.f, 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::uvec4 params { 0u }; // object_count, camera_layers, mode, history_valid
    glm::uvec4 extra { 0u };
  };

  static_assert(sizeof(GpuCullUbo) == 224);

  struct HiZCullPush {
    GpuAddress objects = 0;
    GpuAddress opaque_commands = 0;
    GpuAddress mask_commands = 0;
    GpuAddress counts = 0;
    GpuAddress visibility = 0;
    GpuAddress stats = 0;
    GpuAddress ubo = 0;
    uint32_t max_commands = 0;
    uint32_t clear_commands = 0;
    uint32_t reset_stats = 0;
    uint32_t flags = 0; // bit 0: report culling stats
    uint32_t hiz_tex[6] {};
    uint32_t hiz_samp[6] {};
  };

  static_assert(sizeof(HiZCullPush) == 120);

  GpuCullScope* find_scope(GpuCullingState& state, GpuCullPass pass, uint32_t cascade) {
    if (pass == GpuCullPass::eMainPhase1) {
      return &state.main_phase1;
    }
    if (pass == GpuCullPass::eMainPhase2) {
      return &state.main_phase2;
    }
    if (cascade >= state.shadow.size()) {
      return nullptr;
    }
    return &state.shadow[cascade];
  }

  std::function<hierro::Status(RenderContext&)> make_cull_reset_callback(
    World& world,
    GpuCullPass pass,
    uint32_t cascade,
    bool reset_stats
  ) {
    auto* world_ptr = &world;
    return [world_ptr, pass, cascade, reset_stats](RenderContext& ctx) -> hierro::Status {
      return record_gpu_cull_reset(ctx, *world_ptr, pass, cascade, reset_stats);
    };
  }

  std::function<hierro::Status(RenderContext&)> make_cull_callback(
    World& world,
    GpuCullPass pass,
    uint32_t cascade
  ) {
    auto* world_ptr = &world;
    return [world_ptr, pass, cascade](RenderContext& ctx) -> hierro::Status {
      return record_gpu_cull(ctx, *world_ptr, pass, cascade);
    };
  }

  void initialize_culling_state(
    Renderer& renderer,
    GpuCullingState& state,
    OcclusionCullingInfo& info
  ) {
    state.max_draws = 8192;
    state.created = true;
    state.enabled = true;
    state.fallback_clear_commands = !renderer.supports_draw_indirect_count();
    info.gpu_driven = true;
  }

  hierro::Status prepare_global_culling_buffers(
    Renderer& renderer,
    RenderGraph& graph,
    GpuCullingState& state
  ) {
    HIERRO_ASSIGN_OR_RETURN(
      state.visibility,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = uint64_t(state.max_draws) * sizeof(uint32_t),
          .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      state.stats,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = uint64_t(kStatsWords) * sizeof(uint32_t),
          .usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress,
          .host_visible = true,
          .host_random_access = true,
        }
      )
    );
    state.visibility_id = graph.add_buffer("scene.gpu_cull.visibility", *state.visibility);
    state.stats_id = graph.add_buffer("scene.gpu_cull.stats", *state.stats);
    return hierro::Ok();
  }

  hierro::Status prepare_culling_scope(
    Renderer& renderer,
    RenderGraph& graph,
    GpuCullScope& scope,
    uint32_t max_draws,
    std::string_view name
  ) {
    const uint64_t commands_bytes =
      uint64_t(max_draws) * 2u * sizeof(DrawIndirectCommand);
    const uint64_t counts_bytes = 2u * sizeof(uint32_t);
    HIERRO_ASSIGN_OR_RETURN(
      scope.commands,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = commands_bytes,
          .usage =
            BufferUsage::eStorage | BufferUsage::eIndirect | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      scope.counts,
      Buffer::create(
        renderer,
        BufferDesc {
          .size = counts_bytes,
          .usage =
            BufferUsage::eStorage | BufferUsage::eIndirect | BufferUsage::eDeviceAddress,
          .host_visible = false,
        }
      )
    );
    scope.commands_id = graph.add_buffer(std::string(name) + ".commands", *scope.commands);
    scope.counts_id = graph.add_buffer(std::string(name) + ".counts", *scope.counts);
    return hierro::Ok();
  }

  hierro::Status register_culling_reset_pass(
    RenderGraph& graph,
    World& world,
    const GpuCullingState& state,
    GpuCullScope& scope,
    GpuCullPass kind,
    uint32_t cascade,
    std::string_view name,
    int32_t reset_phase,
    bool enabled,
    bool reset_stats
  ) {
    auto& reset = graph.add_pass(std::string(name) + "_reset");
    reset.set_phase(reset_phase);
    reset.set_enabled(enabled);
    reset.write_buffer(scope.commands_id, scope.counts_id);
    if (reset_stats) {
      reset.write_buffer(state.stats_id);
    }
    HIERRO_RETURN_IF_ERROR(reset.attach_compute_pipeline(state.shader_path, "resetMain"));
    reset.on_execute(make_cull_reset_callback(world, kind, cascade, reset_stats));
    scope.reset_pass = reset.id();
    return hierro::Ok();
  }

  hierro::Status register_culling_compute_pass(
    RenderGraph& graph,
    World& world,
    const GpuCullingState& state,
    GpuCullScope& scope,
    GpuCullPass kind,
    uint32_t cascade,
    std::string_view name,
    int32_t phase,
    bool enabled
  ) {
    auto& cull = graph.add_pass(std::string(name));
    cull.set_phase(phase);
    cull.set_enabled(enabled);
    cull.read_buffer(scope.counts_id);
    cull.write_buffer(scope.commands_id, scope.counts_id);
    if (kind == GpuCullPass::eMainPhase1) {
      cull.write_buffer(state.visibility_id);
    } else if (kind == GpuCullPass::eMainPhase2) {
      cull.read_buffer(state.visibility_id);
    }
    if (kind != GpuCullPass::eShadow) {
      cull.read_buffer(state.stats_id);
      cull.write_buffer(state.stats_id);
    }
    HIERRO_RETURN_IF_ERROR(cull.attach_compute_pipeline(state.shader_path, "compMain"));
    cull.on_execute(make_cull_callback(world, kind, cascade));
    scope.cull_pass = cull.id();
    return hierro::Ok();
  }

  hierro::Status register_cull_passes(
    RenderGraph& graph,
    World& world,
    const GpuCullingState& state,
    GpuCullScope& scope,
    GpuCullPass kind,
    uint32_t cascade,
    std::string_view name,
    int32_t reset_phase,
    int32_t phase,
    bool enabled,
    bool reset_stats
  ) {
    HIERRO_RETURN_IF_ERROR(register_culling_reset_pass(
      graph,
      world,
      state,
      scope,
      kind,
      cascade,
      name,
      reset_phase,
      enabled,
      reset_stats
    ));
    HIERRO_RETURN_IF_ERROR(register_culling_compute_pass(
      graph,
      world,
      state,
      scope,
      kind,
      cascade,
      name,
      phase,
      enabled
    ));
    return hierro::Ok();
  }

  hierro::Status prepare_shadow_culling_passes(
    World& world,
    Renderer& renderer,
    RenderGraph& graph,
    GpuCullingState& state
  ) {
    auto* shadow_targets = world.try_resource<ShadowTargets>();
    const size_t shadow_pass_count =
      shadow_targets ? shadow_targets->shadow_passes.size() : size_t { 0 };
    const uint32_t shadow_count =
      static_cast<uint32_t>(std::min<size_t>(shadow_pass_count, state.shadow.size()));
    state.shadow_cascade_count = shadow_count;
    for (uint32_t cascade = 0; cascade < shadow_count; ++cascade) {
      auto& scope = state.shadow[cascade];
      const std::string name = "scene.gpu_cull.shadow_" + std::to_string(cascade);
      HIERRO_RETURN_IF_ERROR(prepare_culling_scope(renderer, graph, scope, state.max_draws, name));
      HIERRO_RETURN_IF_ERROR(register_cull_passes(
        graph,
        world,
        state,
        scope,
        GpuCullPass::eShadow,
        cascade,
        "gpu_cull_shadow_" + std::to_string(cascade),
        render_phases::kPrepare,
        render_phases::kPrepare,
        true,
        false
      ));
      if (auto* shadow_pass = graph.pass(shadow_targets->shadow_passes[cascade]); shadow_pass) {
        shadow_pass->read_buffer(scope.commands_id, scope.counts_id);
        auto* cull = graph.pass(scope.cull_pass);
        if (cull) {
          shadow_pass->after(*cull);
        }
      }
    }
    return hierro::Ok();
  }

  void attach_main_culling_dependencies(
    RenderGraph& graph,
    SceneTargets& targets,
    GpuCullingState& state
  ) {
    if (auto* main_pass = graph.pass(targets.main_pass); main_pass) {
      main_pass->read_buffer(state.main_phase1.commands_id, state.main_phase1.counts_id);
      auto* cull = graph.pass(state.main_phase1.cull_pass);
      if (cull) {
        main_pass->after(*cull);
      }
    }
  }
} // namespace

GpuCullBucketCounts count_gpu_cull_buckets(
  std::span<const GpuCullObject> objects,
  uint32_t max_draws
) {
  GpuCullBucketCounts counts;
  const size_t count = std::min<size_t>(objects.size(), max_draws);
  for (size_t i = 0; i < count; ++i) {
    const auto& object = objects[i];
    if (object.index_count == 0 || object.bucket > 1u) {
      continue;
    }
    const bool casts_shadows = (object.flags & 2u) != 0u;
    if (object.bucket == 0u) {
      ++counts.opaque;
      if (casts_shadows) {
        ++counts.shadow_opaque;
      }
    } else {
      ++counts.mask;
      if (casts_shadows) {
        ++counts.shadow_mask;
      }
    }
  }
  return counts;
}

uint32_t gpu_cull_batch_limit(
  const GpuCullingState& state,
  GpuCullPass pass,
  bool masked,
  uint32_t cascade
) {
  uint32_t count = 0;
  if (pass == GpuCullPass::eShadow) {
    if (cascade >= state.shadow.size()) {
      return 0;
    }
    count = masked ? state.shadow_mask_count : state.shadow_opaque_count;
  } else {
    count = masked ? state.mask_count : state.opaque_count;
  }
  return std::min(count, state.max_draws);
}

uint32_t gpu_cull_clear_limit(
  const GpuCullingState& state,
  GpuCullPass pass,
  uint32_t cascade
) {
  if (!state.fallback_clear_commands) {
    return 0;
  }
  uint32_t opaque = 0;
  uint32_t mask = 0;
  if (pass == GpuCullPass::eShadow) {
    if (cascade >= state.shadow.size()) {
      return 0;
    }
    opaque = state.shadow_opaque_count;
    mask = state.shadow_mask_count;
  } else {
    opaque = state.opaque_count;
    mask = state.mask_count;
  }
  return std::min(std::max(opaque, mask), state.max_draws);
}

void record_gpu_mdi_call(World& world, uint32_t count) {
  auto* state = world.try_resource<GpuCullingState>();
  if (state && state->created) {
    state->frame_mdi_calls += count;
  }
}

void register_gpu_culling_systems(App& app) {
  if (app.world().has_resource<GpuCullingSystemsMarker>()) {
    return;
  }
  app.world().ensure_resource<GpuCullingSystemsMarker>();
  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status { return update_gpu_culling(world); }
    )
    .in_set<ExtractCullingSet>()
    .after<ExtractCoreSet>();
  app.add_system(Stage::Last, [](World& world) -> hierro::Status {
    return publish_gpu_culling_stats(world);
  });
  app.add_system(Stage::Shutdown, [](World& world) -> hierro::Status {
    auto* state = world.try_resource<GpuCullingState>();
    if (!state) {
      return hierro::Ok();
    }
    if (auto* render = world.try_resource<RenderDevice>(); render && render->renderer) {
      render->renderer->wait_idle();
    }
    auto reset_scope = [](GpuCullScope& scope) {
      scope.commands.reset();
      scope.counts.reset();
    };
    state->visibility.reset();
    state->stats.reset();
    reset_scope(state->main_phase1);
    reset_scope(state->main_phase2);
    for (auto& scope : state->shadow) {
      reset_scope(scope);
    }
    state->created = false;
    state->active = false;
    return hierro::Ok();
  });
}

hierro::Status setup_gpu_culling(World& world, RenderGraph& graph, SceneTargets& targets) {
  world.ensure_resource<CullingStats>();
  auto& info = world.ensure_resource<OcclusionCullingInfo>();
  if (world.has_resource<OcclusionCullingSettings>()) {
    return hierro::Ok();
  }
  if (world.has_resource<GpuCullingState>()) {
    return hierro::Ok();
  }
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  auto& renderer = render->get_renderer();
  auto& state = world.ensure_resource<GpuCullingState>();
  initialize_culling_state(renderer, state, info);
  HIERRO_RETURN_IF_ERROR(prepare_global_culling_buffers(renderer, graph, state));
  HIERRO_RETURN_IF_ERROR(
    prepare_culling_scope(renderer, graph, state.main_phase1, state.max_draws, "scene.gpu_cull.main")
  );
  HIERRO_RETURN_IF_ERROR(register_cull_passes(
    graph,
    world,
    state,
    state.main_phase1,
    GpuCullPass::eMainPhase1,
    0,
    "gpu_cull_main",
    render_phases::kPrepare,
    render_phases::kPrepare,
    true,
    true
  ));
  HIERRO_RETURN_IF_ERROR(prepare_culling_scope(
    renderer,
    graph,
    state.main_phase2,
    state.max_draws,
    "scene.gpu_cull.main_phase2"
  ));
  HIERRO_RETURN_IF_ERROR(register_cull_passes(
    graph,
    world,
    state,
    state.main_phase2,
    GpuCullPass::eMainPhase2,
    0,
    "gpu_cull_main_phase2",
    render_phases::kPrepare,
    render_phases::kGBuffer,
    false,
    false
  ));
  HIERRO_RETURN_IF_ERROR(prepare_shadow_culling_passes(world, renderer, graph, state));
  attach_main_culling_dependencies(graph, targets, state);
  return hierro::Ok();
}

hierro::Status record_gpu_cull_reset(
  RenderContext& ctx,
  World& world,
  GpuCullPass pass,
  uint32_t cascade,
  bool reset_stats
) {
  auto* state = world.try_resource<GpuCullingState>();
  if (!state || !state->created || !state->enabled) {
    return hierro::Ok();
  }
  auto* scope = find_scope(*state, pass, cascade);
  if (!scope || !scope->commands || !scope->counts) {
    return hierro::Ok();
  }
  HiZCullPush push;
  push.opaque_commands = scope->commands->address();
  push.mask_commands =
    scope->commands->address() + state->max_draws * sizeof(DrawIndirectCommand);
  push.counts = scope->counts->address();
  push.stats = reset_stats && state->stats ? state->stats->address() : 0;
  push.max_commands = state->max_draws;
  const uint32_t clear_count = gpu_cull_clear_limit(*state, pass, cascade);
  push.clear_commands = clear_count;
  push.reset_stats = reset_stats && state->stats ? 1u : 0u;
  ctx.push_data(push);
  const uint32_t threads = state->fallback_clear_commands
    ? std::max<uint32_t>(1u, clear_count)
    : 1u;
  ctx.dispatch((threads + kCullLocalSize - 1u) / kCullLocalSize);
  return hierro::Ok();
}

hierro::Status record_gpu_cull(
  RenderContext& ctx,
  World& world,
  GpuCullPass pass,
  uint32_t cascade
) {
  auto* state = world.try_resource<GpuCullingState>();
  if (
    !state || !state->created || !state->enabled || !state->active
    || state->object_count == 0 || state->packed_objects.empty()
  ) {
    return hierro::Ok();
  }
  auto* scope = find_scope(*state, pass, cascade);
  if (!scope || !scope->commands || !scope->counts) {
    return hierro::Ok();
  }
  const auto extent = ctx.extent();
  GpuCullUbo ubo;
  ubo.screen = glm::vec4(
    float(std::max(extent.width, 1u)),
    float(std::max(extent.height, 1u)),
    1.f / float(std::max(extent.width, 1u)),
    1.f / float(std::max(extent.height, 1u))
  );
  uint32_t mode = 0u;
  uint32_t history_valid = 0u;
  uint32_t camera_layers = 0xFFFFFFFFu;
  bool use_hiz_prev = false;
  bool use_hiz_current = false;
  bool update_hiz_history = false;
  glm::mat4 current_view_proj { 1.f };

  if (pass == GpuCullPass::eShadow) {
    const auto* lights = world.try_resource<FrameLights>();
    const auto* cascades = world.try_resource<FrameShadowCascades>();
    if (
      !lights || !cascades || !lights->cast_shadows || cascade >= cascades->count
    ) {
      return hierro::Ok();
    }
    mode = 3u;
    ubo.view_proj = cascades->view_proj[cascade];
    const auto planes = extract_frustum_planes(ubo.view_proj);
    for (size_t i = 0; i < planes.size(); ++i) {
      ubo.frustum_planes[i] = planes[i];
    }
  } else {
    const auto* camera = world.try_resource<FrameCamera>();
    if (!camera || !camera->valid) {
      return hierro::Ok();
    }
    ubo.camera_pos = glm::vec4(camera->camera_pos, 1.f);
    camera_layers = camera->layers.mask;
    current_view_proj = camera->proj * camera->view;
    const auto planes = extract_frustum_planes(camera->view_proj_unjittered);
    for (size_t i = 0; i < planes.size(); ++i) {
      ubo.frustum_planes[i] = planes[i];
    }
    if (pass == GpuCullPass::eMainPhase1) {
      if (state->hiz_active) {
        if (
          extent.width != state->hiz_prev_width
          || extent.height != state->hiz_prev_height
        ) {
          state->hiz_history_valid = false;
        }
        mode = state->hiz_history_valid ? 1u : 0u;
        history_valid = state->hiz_history_valid ? 1u : 0u;
        ubo.view_proj = state->hiz_history_valid ? state->prev_view_proj : current_view_proj;
        use_hiz_prev = state->hiz_history_valid;
        update_hiz_history = true;
      } else {
        mode = 0u;
        ubo.view_proj = current_view_proj;
      }
    } else {
      if (!state->hiz_active) {
        return hierro::Ok();
      }
      mode = 2u;
      history_valid = 1u;
      ubo.view_proj = current_view_proj;
      use_hiz_current = true;
    }
  }
  ubo.params = glm::uvec4(
    state->object_count,
    camera_layers,
    mode,
    history_valid
  );

  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
  const uint64_t frame_serial = ctx.frame_serial();
  if (state->objects_frame_serial != frame_serial || state->objects_address == 0) {
    HIERRO_ASSIGN_OR_RETURN(
      state->objects_address,
      ctx.upload_transient(
        state->packed_objects.data(),
        state->packed_objects.size() * sizeof(GpuCullObject),
        16
      )
    );
    state->objects_frame_serial = frame_serial;
  }
  HiZCullPush push;
  push.objects = state->objects_address;
  push.opaque_commands = scope->commands->address();
  push.mask_commands =
    scope->commands->address() + state->max_draws * sizeof(DrawIndirectCommand);
  push.counts = scope->counts->address();
  push.visibility = state->visibility ? state->visibility->address() : 0;
  push.stats = state->stats ? state->stats->address() : 0;
  push.ubo = ubo_address;
  push.max_commands = state->max_draws;
  const bool report_stats = pass != GpuCullPass::eShadow && state->stats != nullptr;
  push.flags = report_stats ? 1u : 0u;
  if (use_hiz_prev || use_hiz_current) {
    const auto& images = use_hiz_prev ? state->hiz_prev : state->hiz;
    for (uint32_t i = 0; i < images.size(); ++i) {
      HIERRO_ASSIGN_OR_RETURN(auto sampled, ctx.sampled(images[i]));
      push.hiz_tex[i] = sampled.image;
      push.hiz_samp[i] = sampled.sampler;
    }
  }
  ctx.push_data(push);
  ctx.dispatch((state->object_count + kCullLocalSize - 1u) / kCullLocalSize);
  if (update_hiz_history) {
    state->prev_view_proj = current_view_proj;
    state->hiz_prev_width = extent.width;
    state->hiz_prev_height = extent.height;
    state->hiz_history_valid = true;
  }
  return hierro::Ok();
}

hierro::Status update_gpu_culling(World& world) {
  auto* state = world.try_resource<GpuCullingState>();
  if (!state || !state->created) {
    return hierro::Ok();
  }
  state->frame_mdi_calls = 0;
  state->active = false;
  state->opaque_count = 0;
  state->mask_count = 0;
  state->shadow_opaque_count = 0;
  state->shadow_mask_count = 0;
  if (auto* render = world.try_resource<RenderDevice>(); render) {
    auto& graph = render->graph();
    const auto* shadow_settings = world.try_resource<CascadedShadowSettings>();
    const auto* lights = world.try_resource<FrameLights>();
    const uint32_t active_cascades =
      (!lights || lights->cast_shadows) && (!shadow_settings || shadow_settings->enabled)
      ? std::clamp(
          shadow_settings ? shadow_settings->cascade_count : state->shadow_cascade_count,
          0u,
          state->shadow_cascade_count
        )
      : 0u;
    for (uint32_t cascade = 0; cascade < state->shadow_cascade_count; ++cascade) {
      auto& scope = state->shadow[cascade];
      const bool pass_enabled = state->enabled && cascade < active_cascades;
      if (auto* reset = graph.pass(scope.reset_pass); reset) {
        reset->set_enabled(pass_enabled);
      }
      if (auto* cull = graph.pass(scope.cull_pass); cull) {
        cull->set_enabled(pass_enabled);
      }
    }
  }
  auto* draws = world.try_resource<FrameDraws>();
  auto* camera = world.try_resource<FrameCamera>();
  if (state->hiz_available) {
    const auto* hiz_settings = world.try_resource<HiZCullingSettings>();
    state->hiz_active =
      state->hiz_available && (!hiz_settings || hiz_settings->enabled);
    if (!state->hiz_active) {
      state->hiz_history_valid = false;
    }
  } else {
    state->hiz_active = false;
  }
  if (!draws || !camera || !camera->valid) {
    return hierro::Ok();
  }
  const uint32_t count = std::min<uint32_t>(
    static_cast<uint32_t>(draws->items.size()),
    state->max_draws
  );
  state->object_count = count;
  state->packed_objects.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    const auto& draw = draws->items[i];
    GpuCullObject object;
    object.index_count = draw.mesh.index_count;
    if (draw.alpha_mode == AlphaMode::Opaque) {
      object.bucket = 0u;
    } else if (draw.alpha_mode == AlphaMode::Mask) {
      object.bucket = 1u;
    } else {
      object.bucket = 2u;
    }
    object.layers_mask = draw.layers.mask;
    object.flags = draw.local_bounds.valid ? 1u : 0u;
    if (
      draw.alpha_mode != AlphaMode::Blend && draw.mesh.index_count > 0
    ) {
      object.flags |= 2u;
    }
    object.sphere_center_radius = glm::vec4(
      draw.world_sphere_center,
      draw.world_sphere_radius
    );
    if (draw.local_bounds.valid) {
      glm::vec3 world_min(std::numeric_limits<float>::max());
      glm::vec3 world_max(-std::numeric_limits<float>::max());
      for (uint32_t corner = 0; corner < 8; ++corner) {
        const glm::vec3 local {
          (corner & 1u) != 0u ? draw.local_bounds.aabb_max.x : draw.local_bounds.aabb_min.x,
          (corner & 2u) != 0u ? draw.local_bounds.aabb_max.y : draw.local_bounds.aabb_min.y,
          (corner & 4u) != 0u ? draw.local_bounds.aabb_max.z : draw.local_bounds.aabb_min.z,
        };
        const glm::vec3 point = glm::vec3(draw.model * glm::vec4(local, 1.f));
        world_min = glm::min(world_min, point);
        world_max = glm::max(world_max, point);
      }
      object.aabb_min = glm::vec4(world_min, 1.f);
      object.aabb_max = glm::vec4(world_max, 1.f);
    }
    state->packed_objects[i] = object;
  }
  const auto bucket_counts =
    count_gpu_cull_buckets(state->packed_objects, state->max_draws);
  state->opaque_count = bucket_counts.opaque;
  state->mask_count = bucket_counts.mask;
  state->shadow_opaque_count = bucket_counts.shadow_opaque;
  state->shadow_mask_count = bucket_counts.shadow_mask;
  // Transient upload slots reset offsets on reuse every kMaxFramesInFlight
  // frames, so cached object addresses cannot safely outlive their frame.
  state->objects_address = 0;
  state->objects_frame_serial = 0;
  state->active = count > 0;
  return hierro::Ok();
}

hierro::Status publish_gpu_culling_stats(World& world) {
  auto* state = world.try_resource<GpuCullingState>();
  if (!state || !state->created || !state->stats) {
    return hierro::Ok();
  }
  auto* stats = world.try_resource<CullingStats>();
  if (!stats) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(state->stats->invalidate());
  const auto mapped = state->stats->mapped();
  if (mapped.size() < kStatsWords * sizeof(uint32_t)) {
    return hierro::Ok();
  }
  std::array<uint32_t, kStatsWords> values {};
  std::memcpy(values.data(), mapped.data(), values.size() * sizeof(uint32_t));
  stats->gpu_driven_active = state->enabled && state->active;
  stats->gpu_opaque_draws = values[4] + values[6];
  stats->gpu_mask_draws = values[5] + values[7];
  stats->mdi_draw_calls = state->frame_mdi_calls;
  if (state->hiz_available) {
    stats->occlusion_culled = state->hiz_active ? values[2] : 0u;
    if (values[3] > 0) {
      stats->visible_draws =
        values[3] >= values[2] ? values[3] - values[2] : 0u;
    }
  } else {
    stats->occlusion_culled = 0u;
    if (values[3] > 0) {
      stats->visible_draws = values[3];
    }
  }
  return hierro::Ok();
}

} // namespace hierro::scene_internal
