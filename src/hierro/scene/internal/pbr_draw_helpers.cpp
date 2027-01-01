#include "hierro/scene/internal/pbr_draw_helpers.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/app/render_device.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/asset/environment_map.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>

namespace hierro::scene_internal {
namespace {
  struct alignas(16) SceneSkyUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 background_color { 0.08f, 0.10f, 0.14f, 1.f };
    uint32_t env_cubemap_tex = UINT32_MAX;
    uint32_t env_cubemap_sampler = UINT32_MAX;
    float env_intensity = 1.f;
    float pad0 = 0.f;
    glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
  };

  static_assert(sizeof(SceneSkyUbo) == 128);

  struct SceneSkyPush {
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SceneSkyPush) == 8);

  bool visible_draw(
    const FrameCamera& camera,
    const DrawItem& draw,
    bool filter_layers,
    bool cull_frustum,
    const std::array<glm::vec4, 6>& planes
  ) {
    if (filter_layers && !draw.layers.intersects(camera.layers)) {
      return false;
    }
    if (!cull_frustum || !draw.local_bounds.valid) {
      return true;
    }
    return sphere_in_frustum(planes, draw.world_sphere_center, draw.world_sphere_radius);
  }
} // namespace

hierro::Status draw_forward_pbr(
  RenderContext& ctx,
  World& world,
  const FrameCamera& camera,
  Pipeline* opaque_pipeline,
  Pipeline* mask_pipeline,
  Pipeline* blend_pipeline,
  const ForwardPbrDrawOptions& options
) {
  const auto* lights = world.try_resource<FrameLights>();
  const auto* environment = world.try_resource<Environment>();
  auto* render = world.try_resource<RenderDevice>();
  if (!lights || !environment || !render) {
    return hierro::Ok();
  }
  GpuAddress draw_table = 0;
  uint32_t draw_count = 0;
  HIERRO_RETURN_IF_ERROR(prepare_gpu_scene_draws(
    ctx,
    world,
    options.draws,
    options.use_all_draws,
    draw_table,
    draw_count
  ));
  if (draw_count == 0) {
    return hierro::Ok();
  }

  const auto* cascades = world.try_resource<FrameShadowCascades>();
  const auto* clustered =
    options.use_clustered_lights ? world.try_resource<FrameClusteredLights>() : nullptr;
  const auto environment_map =
    resolve_environment_map(world.registry(), render->resources(), camera.entity);

  const auto planes = extract_frustum_planes(camera.proj * camera.view);
  std::vector<uint32_t> selected;
  const size_t source_count = options.indices ? options.indices->size() : options.draws.size();
  selected.reserve(source_count);
  for (size_t i = 0; i < source_count; ++i) {
    const uint32_t index = options.indices ? (*options.indices)[i] : static_cast<uint32_t>(i);
    if (index >= options.draws.size()) {
      continue;
    }
    if (
      visible_draw(
        camera,
        options.draws[index],
        options.filter_layers,
        options.cull_frustum,
        planes
      )
    ) {
      selected.push_back(index);
    }
  }

  std::array<SampledImage, FrameShadowCascades::kMaxCascades> shadows {};
  for (size_t i = 0; i < options.shadow_maps.size(); ++i) {
    HIERRO_ASSIGN_OR_RETURN(shadows[i], ctx.sampled(options.shadow_maps[i]));
  }
  const uint32_t active_cascades = cascades && lights->cast_shadows && !options.shadow_maps.empty()
    ? static_cast<uint32_t>(std::min<size_t>(
        std::min<size_t>(options.shadow_maps.size(), cascades->count),
        FrameShadowCascades::kMaxCascades
      ))
    : 0u;

  std::array<uint32_t, FrameShadowCascades::kMaxCascades> resolutions {};
  const size_t resolution_count =
    std::min<size_t>(options.shadow_resolutions.size(), resolutions.size());
  std::copy_n(options.shadow_resolutions.begin(), resolution_count, resolutions.begin());

  SceneFrameUbo frame;
  fill_scene_frame_ubo(
    frame,
    camera,
    *lights,
    *environment,
    environment_map,
    cascades,
    active_cascades,
    resolutions,
    shadows,
    options.apply_tonemap
  );
  HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
  const ClusterPush cluster = make_cluster_push(clustered);

  const auto* culling = world.try_resource<scene_internal::GpuCullingState>();
  const bool use_gpu_driven = options.use_gpu_driven && culling && culling->created
    && culling->enabled && culling->active && culling->max_draws > 0;

  if (use_gpu_driven) {
    const auto cull_pass = options.gpu_phase2
      ? GpuCullPass::eMainPhase2
      : GpuCullPass::eMainPhase1;
    const auto& scope = options.gpu_phase2 ? culling->main_phase2 : culling->main_phase1;
    const Buffer* commands = scope.commands.get();
    const Buffer* counts = scope.counts.get();
    if (commands && counts) {
      const uint32_t opaque_command_offset = 0u;
      const uint32_t mask_command_offset =
        culling->max_draws * uint32_t(sizeof(DrawIndirectCommand));
      const uint32_t opaque_count_offset = 0u;
      const uint32_t mask_count_offset = uint32_t(sizeof(uint32_t));
      const auto record_batch = [&](Pipeline* pipeline, uint32_t command_offset,
                                    uint32_t count_offset,
                                    uint32_t max_draw_count) -> hierro::Status {
        if (!pipeline || max_draw_count == 0) {
          return hierro::Ok();
        }
        HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
        ctx.push_data(SceneMeshPush { draw_table, frame_address, cluster });
        ctx.draw_indirect_count(
          *commands,
          command_offset,
          *counts,
          count_offset,
          max_draw_count
        );
        record_gpu_mdi_call(world, 1u);
        return hierro::Ok();
      };
      HIERRO_RETURN_IF_ERROR(record_batch(
        opaque_pipeline,
        opaque_command_offset,
        opaque_count_offset,
        gpu_cull_batch_limit(*culling, cull_pass, false)
      ));
      HIERRO_RETURN_IF_ERROR(record_batch(
        mask_pipeline,
        mask_command_offset,
        mask_count_offset,
        gpu_cull_batch_limit(*culling, cull_pass, true)
      ));
    }
  } else {
    const auto draw_cpu_batch =
      [&](Pipeline* pipeline, auto&& predicate) -> hierro::Status {
      if (!pipeline) {
        return hierro::Ok();
      }
      bool has_any = false;
      for (const uint32_t index : selected) {
        if (predicate(options.draws[index])) {
          has_any = true;
          break;
        }
      }
      if (!has_any) {
        return hierro::Ok();
      }
      HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
      ctx.push_data(SceneMeshPush { draw_table, frame_address, cluster });
      for (const uint32_t index : selected) {
        const auto& draw = options.draws[index];
        if (!predicate(draw)) {
          continue;
        }
        ctx.draw(draw.mesh.index_count, 1u, 0u, index);
      }
      return hierro::Ok();
    };
    HIERRO_RETURN_IF_ERROR(
      draw_cpu_batch(opaque_pipeline, [](const DrawItem& draw) {
        return draw.alpha_mode == AlphaMode::Opaque;
      })
    );
    HIERRO_RETURN_IF_ERROR(
      draw_cpu_batch(mask_pipeline, [](const DrawItem& draw) {
        return draw.alpha_mode == AlphaMode::Mask;
      })
    );
  }

  if (options.draw_transparent) {
    std::vector<uint32_t> transparent;
    for (const uint32_t index : selected) {
      if (options.draws[index].alpha_mode == AlphaMode::Blend) {
        transparent.push_back(index);
      }
    }
    if (!transparent.empty() && blend_pipeline) {
      std::sort(transparent.begin(), transparent.end(), [&](uint32_t a, uint32_t b) {
        const glm::vec3 pa = glm::vec3(options.draws[a].model[3]) - camera.camera_pos;
        const glm::vec3 pb = glm::vec3(options.draws[b].model[3]) - camera.camera_pos;
        return glm::dot(pa, pa) > glm::dot(pb, pb);
      });
      HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(blend_pipeline));
      ctx.push_data(SceneMeshPush { draw_table, frame_address, cluster });
      for (const uint32_t index : transparent) {
        const auto& draw = options.draws[index];
        ctx.draw(draw.mesh.index_count, 1u, 0u, index);
      }
    }
  }
  return hierro::Ok();
}

hierro::Status
draw_skybox(RenderContext& ctx, World& world, const FrameCamera& camera, bool apply_tonemap) {
  const auto* settings = world.registry().try_get<Skybox>(camera.entity);
  if (settings && !settings->enabled) {
    return hierro::Ok();
  }
  const auto* environment = world.try_resource<Environment>();
  auto* render = world.try_resource<RenderDevice>();
  if (!environment || !render) {
    return hierro::Ok();
  }
  const auto environment_map =
    resolve_environment_map(world.registry(), render->resources(), camera.entity);

  SceneSkyUbo ubo;
  ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
  ubo.camera_pos = glm::vec4(camera.camera_pos, apply_tonemap ? 1.f : 0.f);
  const float intensity = std::max(settings ? settings->intensity : 1.f, 0.f);
  ubo.background_color = glm::vec4(environment->background_color * intensity, 1.f);
  if (environment_map.valid) {
    ubo.env_cubemap_tex = environment_map.cubemap.texture;
    ubo.env_cubemap_sampler = environment_map.cubemap.sampler;
    ubo.env_intensity = environment_map.intensity * intensity;
    ubo.env_rotation = environment_map.rotation;
  }
  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
  ctx.push_data(SceneSkyPush { ubo_address });
  ctx.draw(3);
  return hierro::Ok();
}

} // namespace hierro::scene_internal
