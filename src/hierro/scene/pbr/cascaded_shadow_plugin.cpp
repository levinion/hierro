#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) ShadowFrame {
    glm::mat4 cascade_view_proj { 1.f };
  };

  static_assert(sizeof(ShadowFrame) == 64);

  struct ShadowPush {
    GpuAddress draws = 0;
    GpuAddress frame = 0;
  };

  static_assert(sizeof(ShadowPush) == 16);
} // namespace

CascadedShadowPlugin::CascadedShadowPlugin(CascadedShadowConfig config) :
  config_(std::move(config)) {}

std::string_view CascadedShadowPlugin::name() const {
  return "cascaded_shadow";
}

std::vector<PluginId> CascadedShadowPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

FrameShadowCascades compute_shadow_cascades(
  const FrameCamera& camera,
  const FrameLights& lights,
  const CascadedShadowSettings& settings,
  const std::array<float, FrameShadowCascades::kMaxCascades>& resolutions
) {
  FrameShadowCascades result;
  result.blend = std::clamp(settings.cascade_blend, 0.f, 0.3f);
  result.debug = settings.debug_cascades;
  if (!settings.enabled || !camera.valid || !lights.cast_shadows) {
    return result;
  }

  const uint32_t cascade_count = std::clamp(settings.cascade_count, 1u, 4u);
  const float split_lambda = std::clamp(settings.split_lambda, 0.f, 1.f);
  const float near_z = std::max(camera.near_plane, 0.05f);
  const float shadow_distance = std::min(settings.max_distance, lights.shadow_max_distance);
  const float far_z = std::clamp(shadow_distance, near_z + 0.1f, camera.far_plane);
  const glm::vec3 direction =
    glm::vec3(scene_internal::normalized_light_direction(lights.directional_dir));
  const glm::vec3 up = std::abs(glm::dot(direction, glm::vec3(0.f, 1.f, 0.f))) > 0.99f
    ? glm::vec3(0.f, 0.f, 1.f)
    : glm::vec3(0.f, 1.f, 0.f);
  const float tan_half_fov = std::tan(glm::radians(camera.fov_y_deg) * 0.5f);
  const float aspect = camera.aspect_ratio > 0.f ? camera.aspect_ratio : 1.f;
  float split_near = near_z;
  for (uint32_t i = 0; i < cascade_count; ++i) {
    const float p = float(i + 1) / float(cascade_count);
    const float log_split = near_z * std::pow(far_z / near_z, p);
    const float uniform_split = near_z + (far_z - near_z) * p;
    const float split_far = glm::mix(uniform_split, log_split, split_lambda);
    const float current_near = split_near;
    split_near = split_far;

    std::array<glm::vec3, 8> corners {};
    size_t corner_index = 0;
    for (const float depth : { current_near, split_far }) {
      const float h = depth * tan_half_fov;
      const float w = h * aspect;
      for (float y : { -h, h }) {
        for (float x : { -w, w }) {
          corners[corner_index++] = glm::vec3(camera.camera_world * glm::vec4(x, y, -depth, 1.f));
        }
      }
    }
    glm::vec3 center(0.f);
    for (const auto& corner : corners) {
      center += corner;
    }
    center /= float(corners.size());
    float radius = 0.f;
    for (const auto& corner : corners) {
      radius = std::max(radius, glm::length(corner - center));
    }
    radius = std::ceil(radius * 16.f) / 16.f;

    const float resolution = std::max(resolutions[i], 1.f);
    const float texel_world = (2.f * radius) / resolution;
    const glm::mat4 origin_light_view =
      glm::lookAt(-direction * (radius * 2.f), glm::vec3(0.f), up);
    const glm::vec4 center_light = origin_light_view * glm::vec4(center, 1.f);
    const glm::vec3 snapped_light(
      std::floor(center_light.x / texel_world) * texel_world,
      std::floor(center_light.y / texel_world) * texel_world,
      center_light.z
    );
    const glm::vec3 snapped_center =
      glm::vec3(glm::inverse(origin_light_view) * glm::vec4(snapped_light, 1.f));
    const glm::vec3 light_pos = snapped_center - direction * (radius * 3.f);
    auto light_projection = glm::ortho(-radius, radius, -radius, radius, 0.01f, radius * 5.f);
    light_projection[1][1] *= -1.f;
    result.view_proj[i] = light_projection * glm::lookAt(light_pos, snapped_center, up);
    result.split_depths[i] = split_far;
    result.world_texel[i] = texel_world;
  }
  result.count = cascade_count;
  return result;
}

namespace {

struct ShadowPipelines {
  Pipeline* opaque = nullptr;
  Pipeline* mask = nullptr;
};

uint32_t cascade_resolution(const CascadedShadowConfig& config, uint32_t cascade_index) {
  const uint32_t base_resolution = std::max(1u, config.resolution);
  if (config.downscale_far_cascades && cascade_index > 0) {
    return std::max(512u, base_resolution / 2u);
  }
  return base_resolution;
}

CascadedShadowSettings make_initial_shadow_settings(const CascadedShadowConfig& config) {
  CascadedShadowSettings settings;
  settings.enabled = config.enabled;
  settings.cascade_count = std::clamp(config.cascade_count, 1u, 4u);
  settings.split_lambda = std::clamp(config.split_lambda, 0.f, 1.f);
  settings.max_distance = std::max(config.max_distance, 0.1f);
  settings.cascade_blend = std::clamp(config.cascade_blend, 0.f, 0.3f);
  settings.bias = std::max(config.bias, 0.f);
  settings.debug_cascades = config.debug_cascades;
  return settings;
}

void draw_cascaded_shadow_debug_panel(World& world, DebugUi& ui) {
  auto* settings = world.try_resource<CascadedShadowSettings>();
  if (!settings) {
    return;
  }
  std::array<std::string_view, 4> presets { "Off", "Low", "Medium", "High" };
  int preset = static_cast<int>(
    settings->enabled
      ? (settings->cascade_count <= 1
           ? ShadowPreset::Low
           : (settings->cascade_count <= 2 ? ShadowPreset::Medium : ShadowPreset::High))
      : ShadowPreset::Off
  );
  if (ui.combo("Preset", preset, presets)) {
    apply_preset(*settings, static_cast<ShadowPreset>(preset));
  }
  ui.checkbox("Enabled", settings->enabled);
  int cascades = static_cast<int>(settings->cascade_count);
  if (ui.slider_int("Cascades", cascades, 1, 4)) {
    settings->cascade_count = static_cast<uint32_t>(cascades);
  }
  ui.slider_float("Split lambda", settings->split_lambda, 0.f, 1.f);
  ui.slider_float("Max distance", settings->max_distance, 5.f, 150.f);
  ui.slider_float("Blend", settings->cascade_blend, 0.f, 0.3f);
  ui.slider_float("Bias", settings->bias, 0.f, 0.01f, "%.5f");
  ui.checkbox("Debug cascades", settings->debug_cascades);
}

hierro::Status extract_shadow_cascades(
  World& world,
  const CascadedShadowConfig& config
) {
  auto* camera = world.try_resource<FrameCamera>();
  auto* lights = world.try_resource<FrameLights>();
  if (!camera || !lights) {
    return hierro::Ok();
  }
  const auto& shadow_settings = world.resource<CascadedShadowSettings>();
  if (auto* frame_lights = world.try_resource<FrameLights>(); frame_lights) {
    frame_lights->shadow_bias = shadow_settings.bias;
  }
  const uint32_t count = std::clamp(shadow_settings.cascade_count, 1u, 4u);
  std::array<float, FrameShadowCascades::kMaxCascades> resolutions {};
  for (uint32_t i = 0; i < FrameShadowCascades::kMaxCascades; ++i) {
    resolutions[i] = static_cast<float>(cascade_resolution(config, i));
  }
  if (auto* render = world.try_resource<RenderDevice>(); render) {
    const auto& shadow_targets = world.ensure_resource<ShadowTargets>();
    for (size_t i = 0; i < shadow_targets.shadow_passes.size(); ++i) {
      if (auto* pass = render->graph().pass(shadow_targets.shadow_passes[i]); pass) {
        pass->set_enabled(shadow_settings.enabled && i < count);
      }
    }
    for (uint32_t i = 0; i < count && i < shadow_targets.shadow_maps.size(); ++i) {
      const auto shadow_map = shadow_targets.shadow_maps[i];
      if (shadow_map == ImageId{}) {
        continue;
      }
      if (
        const auto extent = render->graph().image_extent(shadow_map);
        extent && extent->width > 0
      ) {
        resolutions[i] = static_cast<float>(extent->width);
      }
    }
  }
  world.resource<FrameShadowCascades>() =
    compute_shadow_cascades(*camera, *lights, shadow_settings, resolutions);
  return hierro::Ok();
}

hierro::Status draw_shadow_mdi_batch(
  RenderContext& ctx,
  World& world,
  Pipeline* pipeline,
  const Buffer& commands,
  const Buffer& counts,
  uint32_t command_offset,
  uint32_t count_offset,
  uint32_t max_draw_count,
  const ShadowPush& push
) {
  if (!pipeline || max_draw_count == 0) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
  ctx.push_data(push);
  ctx.draw_indirect_count(
    commands,
    command_offset,
    counts,
    count_offset,
    max_draw_count
  );
  scene_internal::record_gpu_mdi_call(world, 1u);
  return hierro::Ok();
}

hierro::Status draw_shadow_cascade_gpu(
  RenderContext& ctx,
  World& world,
  const scene_internal::GpuCullingState& gpu_state,
  uint32_t cascade_index,
  const ShadowPipelines& pipelines,
  const ShadowPush& push
) {
  const auto& scope = gpu_state.shadow[cascade_index];
  const uint32_t mask_offset = gpu_state.max_draws * sizeof(DrawIndirectCommand);
  HIERRO_RETURN_IF_ERROR(draw_shadow_mdi_batch(
    ctx,
    world,
    pipelines.opaque,
    *scope.commands,
    *scope.counts,
    0u,
    0u,
    scene_internal::gpu_cull_batch_limit(
      gpu_state,
      scene_internal::GpuCullPass::eShadow,
      false,
      cascade_index
    ),
    push
  ));
  HIERRO_RETURN_IF_ERROR(draw_shadow_mdi_batch(
    ctx,
    world,
    pipelines.mask,
    *scope.commands,
    *scope.counts,
    mask_offset,
    sizeof(uint32_t),
    scene_internal::gpu_cull_batch_limit(
      gpu_state,
      scene_internal::GpuCullPass::eShadow,
      true,
      cascade_index
    ),
    push
  ));
  return hierro::Ok();
}

bool shadow_draw_in_batch(
  const DrawItem& draw,
  const std::array<glm::vec4, 6>& planes,
  bool masked
) {
  if ((draw.alpha_cutoff > 0.f) != masked) {
    return false;
  }
  if (
    draw.local_bounds.valid
    && !scene_internal::sphere_in_frustum(
      planes,
      draw.world_sphere_center,
      draw.world_sphere_radius
    )
  ) {
    return false;
  }
  return true;
}

hierro::Status draw_shadow_cpu_batch(
  RenderContext& ctx,
  const FrameDraws& draws,
  const std::array<glm::vec4, 6>& planes,
  bool masked,
  Pipeline* pipeline,
  const ShadowPush& push
) {
  bool has_any = false;
  for (const auto& draw : draws.items) {
    if (!shadow_draw_in_batch(draw, planes, masked)) {
      continue;
    }
    has_any = true;
    break;
  }
  if (!has_any || !pipeline) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
  ctx.push_data(push);
  for (size_t index = 0; index < draws.items.size(); ++index) {
    const auto& draw = draws.items[index];
    if (!shadow_draw_in_batch(draw, planes, masked)) {
      continue;
    }
    ctx.draw(draw.mesh.index_count, 1u, 0u, static_cast<uint32_t>(index));
  }
  return hierro::Ok();
}

hierro::Status draw_shadow_cascade_cpu(
  RenderContext& ctx,
  const FrameDraws& draws,
  const glm::mat4& cascade_view_proj,
  const ShadowPipelines& pipelines,
  const ShadowPush& push
) {
  const auto planes = scene_internal::extract_frustum_planes(cascade_view_proj);
  HIERRO_RETURN_IF_ERROR(draw_shadow_cpu_batch(
    ctx,
    draws,
    planes,
    false,
    pipelines.opaque,
    push
  ));
  HIERRO_RETURN_IF_ERROR(draw_shadow_cpu_batch(
    ctx,
    draws,
    planes,
    true,
    pipelines.mask,
    push
  ));
  return hierro::Ok();
}

hierro::Status execute_shadow_cascade_pass(
  World& world,
  RenderContext& ctx,
  uint32_t cascade_index,
  const ShadowPipelines& pipelines
) {
  const auto* lights = world.try_resource<FrameLights>();
  const auto* cascades = world.try_resource<FrameShadowCascades>();
  const auto* draws = world.try_resource<FrameDraws>();
  if (
    !lights || !cascades || !draws || !lights->cast_shadows
    || cascade_index >= cascades->count
  ) {
    return hierro::Ok();
  }
  GpuAddress draw_table = 0;
  uint32_t table_count = 0;
  HIERRO_RETURN_IF_ERROR(scene_internal::prepare_gpu_scene_draws(
    ctx,
    world,
    draws->items,
    false,
    draw_table,
    table_count
  ));
  if (table_count == 0) {
    return hierro::Ok();
  }
  ShadowFrame frame { cascades->view_proj[cascade_index] };
  HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
  const auto* gpu_state = world.try_resource<scene_internal::GpuCullingState>();
  const bool gpu_driven = gpu_state && gpu_state->created && gpu_state->enabled
    && gpu_state->active && cascade_index < gpu_state->shadow_cascade_count
    && gpu_state->shadow[cascade_index].commands
    && gpu_state->shadow[cascade_index].counts;
  const ShadowPush push { draw_table, frame_address };
  if (gpu_driven) {
    return draw_shadow_cascade_gpu(
      ctx,
      world,
      *gpu_state,
      cascade_index,
      pipelines,
      push
    );
  }
  return draw_shadow_cascade_cpu(
    ctx,
    *draws,
    cascades->view_proj[cascade_index],
    pipelines,
    push
  );
}

hierro::Status setup_shadow_passes(
  World& world,
  const CascadedShadowConfig& config
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render) {
    return hierro::Ok();
  }
  auto& graph = render->graph();
  auto& shadow_targets = world.ensure_resource<ShadowTargets>();
  shadow_targets.shadow_maps.clear();
  shadow_targets.shadow_passes.clear();
  const uint32_t count = std::clamp(config.cascade_count, 1u, 4u);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t resolution = cascade_resolution(config, i);
    auto shadow_map = graph.add_depth_target(Format::eD32Sfloat, { resolution, resolution });
    graph.set_debug_name(shadow_map, "scene.shadow_map." + std::to_string(i));
    shadow_targets.shadow_maps.push_back(shadow_map);
    auto& shadow_pass = graph.add_pass("mesh_shadow_" + std::to_string(i));
    shadow_pass.set_phase(render_phases::kShadow);
    shadow_targets.shadow_passes.push_back(shadow_pass.id());
    shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
    HIERRO_RETURN_IF_ERROR(shadow_pass.attach_pipeline(
      config.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eBack, .fragment_entry = "" }
    ));
    HIERRO_ASSIGN_OR_RETURN(
      auto* mask_pipeline,
      shadow_pass.create_pipeline(
        config.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .fragment_entry = "fragMaskMain",
        }
      )
    );
    const ShadowPipelines pipelines { shadow_pass.pipeline, mask_pipeline };
    World* world_ptr = &world;
    shadow_pass.on_execute(
      [world_ptr, i, pipelines](RenderContext& ctx) -> hierro::Status {
        return execute_shadow_cascade_pass(*world_ptr, ctx, i, pipelines);
      }
    );
  }
  return hierro::Ok();
}

} // namespace

hierro::Status CascadedShadowPlugin::build(App& app) {
  const auto settings = make_initial_shadow_settings(this->config_);
  app.world().ensure_resource<CascadedShadowSettings>(settings);
  app.world().ensure_resource<FrameShadowCascades>();

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Cascaded Shadows",
      140,
      false,
      draw_cascaded_shadow_debug_panel
    );
  });

  app.add_system(Stage::RenderExtract, [this](World& world) -> hierro::Status {
    return extract_shadow_cascades(world, this->config_);
  });

  app
    .add_system(Stage::Startup, [this](World& world) -> hierro::Status {
      return setup_shadow_passes(world, this->config_);
    })
    .in_set<render_startup_sets::Prepare>()
    .in_set<ShadowSetupSet>();
  return hierro::Ok();
}

} // namespace hierro
