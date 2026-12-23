#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/lighting_ubo.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/internal/scene_markers.hpp"
#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) GbufferFrame {
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
  };

  static_assert(sizeof(GbufferFrame) == 128);

  struct alignas(16) DeferredLightingUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 clear_color { 0.f, 0.f, 0.f, 1.f };
    glm::vec4 ambient_color { 1.f, 1.f, 1.f, 0.25f };
    std::array<glm::vec4, 9> sh_irradiance {};
    uint32_t env_cubemap_tex = UINT32_MAX;
    uint32_t env_cubemap_sampler = UINT32_MAX;
    float env_max_mip = 0.f;
    float env_intensity = 1.f;
    glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
    float shadow_bias = 0.0005f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t use_shadow = 0;
    uint32_t local_light_count = 0;
    uint32_t apply_tonemap = 0;
    uint32_t diffuse_model = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    alignas(16) std::array<LocalLightData, scene_internal::kFallbackLocalLights> local_lights {};
    alignas(16) scene_internal::CascadeUboData cascades {};
  };

  static_assert(sizeof(DeferredLightingUbo) == 2816);

  struct DeferredLightingPush {
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t emissive_tex = UINT32_MAX;
    uint32_t emissive_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t shadow_tex = UINT32_MAX;
    uint32_t shadow_samp = UINT32_MAX;
    GpuAddress ubo = 0;
    scene_internal::ClusterPush cluster {};
    uint32_t ao_tex = UINT32_MAX;
    uint32_t ao_samp = UINT32_MAX;
    uint32_t contact_shadow_tex = UINT32_MAX;
    uint32_t contact_shadow_samp = UINT32_MAX;
    uint32_t ao_flags = 0;
    uint32_t contact_shadow_flags = 0;
  };

  static_assert(sizeof(DeferredLightingPush) == 112);

  struct GbufferPush {
    GpuAddress draws = 0;
    GpuAddress frame = 0;
  };

  static_assert(sizeof(GbufferPush) == 16);

} // namespace

DeferredPbrPlugin::DeferredPbrPlugin(DeferredPbrConfig config) : config_(std::move(config)) {}

std::string_view DeferredPbrPlugin::name() const {
  return "deferred_pbr";
}

std::vector<PluginId> DeferredPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status DeferredPbrPlugin::build(App& app) {
  if (app.world().has_resource<MainRendererPluginMarker>()) {
    return hierro::InvalidArgument("a main renderer plugin is already registered");
  }
  app.world().ensure_resource<MainRendererPluginMarker>();
  scene_internal::register_gpu_culling_systems(app);
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    auto& gbuffer_targets = world.ensure_resource<GbufferTargets>();
    const auto* shadow_targets = world.try_resource<ShadowTargets>();
    const size_t shadow_map_count = shadow_targets ? shadow_targets->shadow_maps.size() : 0u;
    auto* world_ptr = &world;
    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_cascade_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size() && i < shadow_map_count; ++i) {
      const auto shadow = shadow_targets->shadow_maps[i];
      if (shadow == ImageId{}) {
        continue;
      }
      shadow_maps[shadow_cascade_count++] = shadow;
      if (const auto extent = graph.image_extent(shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    ImageId color_target = this->config_.target;
    bool apply_tonemap = false;
    if (this->config_.hdr_target && color_target == ImageId::swapchain()) {
      color_target = graph.add_color_target(this->config_.hdr_format);
    } else {
      apply_tonemap = color_target == ImageId::swapchain();
    }

    const bool external_gbuffer =
      gbuffer_targets.albedo != ImageId{} && gbuffer_targets.normal != ImageId{}
      && gbuffer_targets.material != ImageId{} && targets.main_depth != ImageId{};

    ImageId g_albedo = external_gbuffer ? gbuffer_targets.albedo
                                        : graph.add_color_target(Format::eR8G8B8A8Unorm);
    ImageId g_normal = external_gbuffer ? gbuffer_targets.normal
                                        : graph.add_color_target(Format::eR16G16B16A16F);
    ImageId g_emissive = external_gbuffer ? gbuffer_targets.material
                                          : graph.add_color_target(Format::eR16G16B16A16F);
    ImageId depth =
      external_gbuffer ? targets.main_depth : graph.add_depth_target(Format::eD32Sfloat);
    targets.base_hdr_color = color_target;
    targets.hdr_color = color_target;
    targets.main_depth = depth;
    gbuffer_targets.albedo = g_albedo;
    gbuffer_targets.normal = g_normal;
    gbuffer_targets.material = g_emissive;
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.scene_color = color_target;

    if (!external_gbuffer) {
      auto& gbuffer = graph.add_pass("deferred_gbuffer");
      gbuffer.set_phase(render_phases::kGBuffer);
      targets.main_pass = gbuffer.id();
      gbuffer.write_color(ColorAttachment { g_albedo, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
        .write_color(ColorAttachment { g_normal, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
        .write_color(ColorAttachment { g_emissive, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
        .write(depth)
        .clear_depth(0.f);
      HIERRO_RETURN_IF_ERROR(gbuffer.attach_pipeline(
        this->config_.gbuffer_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .depth_compare = CompareOp::eGreaterOrEqual,
          .fragment_entry = "fragMain",
        }
      ));
      HIERRO_ASSIGN_OR_RETURN(
        auto* gbuffer_mask_pipeline,
        gbuffer.create_pipeline(
          this->config_.gbuffer_shader_path,
          GraphicsPipelineState {
            .cull_mode = CullMode::eBack,
            .depth_compare = CompareOp::eGreaterOrEqual,
            .fragment_entry = "fragMaskMain",
          }
        )
      );
      auto& gbuffer_phase2 = graph.add_pass("deferred_gbuffer_phase2");
      gbuffer_phase2.set_phase(render_phases::kGBuffer);
      targets.main_phase2_pass = gbuffer_phase2.id();
      gbuffer_phase2
        .write_color(ColorAttachment { g_albedo, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
        .write_color(ColorAttachment { g_normal, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
        .write_color(ColorAttachment { g_emissive, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
        .write_depth(DepthAttachment { depth, LoadOp::eLoad, 0.f, 0 });
      HIERRO_RETURN_IF_ERROR(gbuffer_phase2.attach_pipeline(
        this->config_.gbuffer_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .depth_compare = CompareOp::eGreaterOrEqual,
          .fragment_entry = "fragMain",
        }
      ));
      HIERRO_ASSIGN_OR_RETURN(
        auto* gbuffer_phase2_mask_pipeline,
        gbuffer_phase2.create_pipeline(
          this->config_.gbuffer_shader_path,
          GraphicsPipelineState {
            .cull_mode = CullMode::eBack,
            .depth_compare = CompareOp::eGreaterOrEqual,
            .fragment_entry = "fragMaskMain",
          }
        )
      );
      gbuffer_phase2.set_enabled(false);

      const auto draw_gbuffer =
        [world_ptr,
         gbuffer_pipeline = gbuffer.pipeline,
         gbuffer_phase2_pipeline = gbuffer_phase2.pipeline,
         gbuffer_mask_pipeline,
         gbuffer_phase2_mask_pipeline](RenderContext& ctx, bool phase2) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& draws = world_ptr->resource<FrameDraws>();
        const auto& visible_draws = world_ptr->resource<VisibleDraws>();
        GpuAddress draw_table = 0;
        uint32_t table_count = 0;
        HIERRO_RETURN_IF_ERROR(scene_internal::prepare_gpu_scene_draws(
          ctx,
          *world_ptr,
          draws.items,
          false,
          draw_table,
          table_count
        ));
        if (table_count == 0) {
          return hierro::Ok();
        }
        GbufferFrame frame { camera.view, camera.proj };
        HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
        const auto* culling = world_ptr->try_resource<scene_internal::GpuCullingState>();
        const bool use_gpu_driven = culling && culling->created && culling->enabled
          && culling->active && culling->max_draws > 0;
        if (use_gpu_driven) {
          const auto cull_pass = phase2
            ? scene_internal::GpuCullPass::eMainPhase2
            : scene_internal::GpuCullPass::eMainPhase1;
          const auto& scope = phase2 ? culling->main_phase2 : culling->main_phase1;
          const Buffer* commands = scope.commands.get();
          const Buffer* counts = scope.counts.get();
          if (!commands || !counts) {
            return hierro::Ok();
          }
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
            ctx.push_data(GbufferPush { draw_table, frame_address });
            ctx.draw_indirect_count(
              *commands,
              command_offset,
              *counts,
              count_offset,
              max_draw_count
            );
            scene_internal::record_gpu_mdi_call(*world_ptr, 1u);
            return hierro::Ok();
          };
          HIERRO_RETURN_IF_ERROR(record_batch(
            phase2 ? gbuffer_phase2_pipeline : gbuffer_pipeline,
            opaque_command_offset,
            opaque_count_offset,
            scene_internal::gpu_cull_batch_limit(*culling, cull_pass, false)
          ));
          HIERRO_RETURN_IF_ERROR(record_batch(
            phase2 ? gbuffer_phase2_mask_pipeline : gbuffer_mask_pipeline,
            mask_command_offset,
            mask_count_offset,
            scene_internal::gpu_cull_batch_limit(*culling, cull_pass, true)
          ));
          return hierro::Ok();
        }
        if (phase2) {
          return hierro::Ok();
        }
        const auto draw_cpu_batch =
          [&](Pipeline* pipeline, bool masked) -> hierro::Status {
          if (!pipeline) {
            return hierro::Ok();
          }
          bool has_any = false;
          for (const uint32_t draw_index : visible_draws.visible) {
            if (draw_index >= draws.items.size()) {
              continue;
            }
            const auto& draw = draws.items[draw_index];
            if (
              draw.alpha_mode != AlphaMode::Blend
              && (draw.alpha_mode == AlphaMode::Mask) == masked
            ) {
              has_any = true;
              break;
            }
          }
          if (!has_any) {
            return hierro::Ok();
          }
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
          ctx.push_data(GbufferPush { draw_table, frame_address });
          for (const uint32_t draw_index : visible_draws.visible) {
            if (draw_index >= draws.items.size()) {
              continue;
            }
            const auto& draw = draws.items[draw_index];
            if (
              draw.alpha_mode == AlphaMode::Blend
              || (draw.alpha_mode == AlphaMode::Mask) != masked
            ) {
              continue;
            }
            ctx.draw(draw.mesh.index_count, 1u, 0u, draw_index);
          }
          return hierro::Ok();
        };
        HIERRO_RETURN_IF_ERROR(draw_cpu_batch(
          phase2 ? gbuffer_phase2_pipeline : gbuffer_pipeline,
          false
        ));
        HIERRO_RETURN_IF_ERROR(draw_cpu_batch(
          phase2 ? gbuffer_phase2_mask_pipeline : gbuffer_mask_pipeline,
          true
        ));
        return hierro::Ok();
      };

      gbuffer.on_execute([draw_gbuffer](RenderContext& ctx) -> hierro::Status {
        return draw_gbuffer(ctx, false);
      });
      gbuffer_phase2.on_execute([draw_gbuffer](RenderContext& ctx) -> hierro::Status {
        return draw_gbuffer(ctx, true);
      });
    }

    auto& lighting = graph.add_pass("deferred_lighting");
    lighting.set_phase(render_phases::kMainOpaque);
    gbuffer_targets.deferred_lighting_pass = lighting.id();
    if (const auto* clustered_targets = world.try_resource<ClusteredLightTargets>()) {
      if (clustered_targets->grid != BufferId{}) {
        lighting.read_buffer(clustered_targets->grid);
      }
      if (clustered_targets->indices != BufferId{}) {
        lighting.read_buffer(clustered_targets->indices);
      }
      for (const auto buffer : clustered_targets->light_buffers) {
        if (buffer != BufferId{}) {
          lighting.read_buffer(buffer);
        }
      }
    }
    lighting.read(g_albedo, g_normal, g_emissive, depth);
    for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
      lighting.read(shadow_maps[i]);
    }
    lighting.write_color(
      ColorAttachment { color_target, LoadOp::eClear, this->config_.clear_color }
    );
    HIERRO_RETURN_IF_ERROR(lighting.attach_pipeline(
      this->config_.lighting_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    lighting.on_execute(
      [world_ptr,
       g_albedo,
       g_normal,
       g_emissive,
       depth,
       shadow_maps,
       shadow_cascade_count,
       shadow_resolutions,
       apply_tonemap,
       this](RenderContext& ctx) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& lights = world_ptr->resource<FrameLights>();
        const auto& environment = world_ptr->resource<Environment>();
        const auto& environment_map = world_ptr->resource<FrameEnvironmentMap>();
        const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
        HIERRO_ASSIGN_OR_RETURN(auto albedo, ctx.sampled(g_albedo));
        HIERRO_ASSIGN_OR_RETURN(auto normal, ctx.sampled(g_normal));
        HIERRO_ASSIGN_OR_RETURN(auto emissive, ctx.sampled(g_emissive));
        HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        SampledImage ao_image {};
        uint32_t ao_flags = 0;
        const auto* gtao_targets = world_ptr->try_resource<GtaoTargets>();
        if (gtao_targets && gtao_targets->ao_filtered != ImageId{}) {
          HIERRO_ASSIGN_OR_RETURN(ao_image, ctx.sampled(gtao_targets->ao_filtered));
          const auto* settings = camera.entity != entt::null
            ? world_ptr->registry().try_get<AmbientOcclusion>(camera.entity)
            : nullptr;
          if (settings && settings->enabled) {
            ao_flags |= 1u;
            if (settings->multi_bounce) {
              ao_flags |= 2u;
            }
            if (settings->debug_view) {
              ao_flags |= 4u;
            }
          }
        }
        SampledImage contact_shadow_image {};
        uint32_t contact_shadow_flags = 0;
        const auto* contact_targets = world_ptr->try_resource<ContactShadowTargets>();
        if (contact_targets && contact_targets->contact_shadow != ImageId{}) {
          HIERRO_ASSIGN_OR_RETURN(
            contact_shadow_image,
            ctx.sampled(contact_targets->contact_shadow)
          );
          const auto* settings = camera.entity != entt::null
            ? world_ptr->registry().try_get<ContactShadows>(camera.entity)
            : nullptr;
          if (settings && settings->enabled) {
            contact_shadow_flags |= 1u;
            if (settings->debug_view) {
              contact_shadow_flags |= 2u;
            }
          }
        }
        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
          HIERRO_ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
        }
        const auto* clustered = world_ptr->try_resource<FrameClusteredLights>();
        const auto cluster = scene_internal::make_cluster_push(clustered);
        DeferredLightingUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
        ubo.view = camera.view;
        ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        ubo.light_dir = scene_internal::normalized_light_direction(lights.directional_dir);
        ubo.light_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
        ubo.clear_color = glm::vec4(
          this->config_.clear_color[0],
          this->config_.clear_color[1],
          this->config_.clear_color[2],
          this->config_.clear_color[3]
        );
        ubo.ambient_color = glm::vec4(environment.ambient_color, environment.ambient_intensity);
        ubo.sh_irradiance = environment_map.sh_irradiance;
        ubo.env_cubemap_tex = environment_map.valid ? environment_map.cubemap.texture : UINT32_MAX;
        ubo.env_cubemap_sampler =
          environment_map.valid ? environment_map.cubemap.sampler : UINT32_MAX;
        ubo.env_max_mip = environment_map.valid ? environment_map.max_mip : 0.f;
        ubo.env_intensity = environment_map.valid ? environment_map.intensity : 1.f;
        ubo.env_rotation =
          environment_map.valid ? environment_map.rotation : glm::vec4(1.f, 0.f, 0.f, 0.f);
        ubo.shadow_bias = lights.shadow_bias;
        ubo.shadow_texel = 1.f / float(std::max(shadow_resolutions[0], 1u));
        ubo.use_shadow = 0;
        ubo.local_light_count = static_cast<uint32_t>(
          std::min<size_t>(lights.local_lights.size(), scene_internal::kFallbackLocalLights)
        );
        for (uint32_t i = 0; i < ubo.local_light_count; ++i) {
          ubo.local_lights[i] = lights.local_lights[i];
        }
        ubo.apply_tonemap = apply_tonemap ? 1u : 0u;
        ubo.diffuse_model = static_cast<uint32_t>(environment.diffuse_model);
        const uint32_t active_cascades =
          cascades && lights.cast_shadows ? std::min(shadow_cascade_count, cascades->count) : 0u;
        scene_internal::fill_cascade_ubo(
          ubo.cascades,
          cascades,
          active_cascades,
          shadow_resolutions,
          shadows
        );
        HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          DeferredLightingPush {
            albedo.image,
            albedo.sampler,
            normal.image,
            normal.sampler,
            emissive.image,
            emissive.sampler,
            depth_image.image,
            depth_image.sampler,
            shadows[0].image,
            shadows[0].sampler,
            ubo_address,
            cluster,
            ao_image.image,
            ao_image.sampler,
            contact_shadow_image.image,
            contact_shadow_image.sampler,
            ao_flags,
            contact_shadow_flags,
          }
        );
        ctx.draw(3);
        return hierro::Ok();
      }
    );
    HIERRO_RETURN_IF_ERROR(scene_internal::setup_gpu_culling(world, graph, targets));
    return hierro::Ok();
  }).in_set<render_startup_sets::MainRenderer>();
  return hierro::Ok();
}

} // namespace hierro
