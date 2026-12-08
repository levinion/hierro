#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/lighting_ubo.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/sss_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) DeferredGbufferUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 color_tint { 1.f };
    glm::vec4 emissive_add { 0.f };
    glm::vec4 material_params { 0.f };
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    float alpha_cutoff = 0.f;
    uint32_t skinning_valid = 0;
    uint64_t skin_weights_address = 0;
    uint64_t joint_matrices_address = 0;
  };

  static_assert(sizeof(DeferredGbufferUbo) == 384);

  struct alignas(16) DeferredLightingUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 clear_color { 0.f, 0.f, 0.f, 1.f };
    glm::vec4 sky_zenith { 0.f };
    glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    float ibl_intensity = 0.85f;
    float shadow_bias = 0.0005f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t use_shadow = 0;
    uint32_t local_light_count = 0;
    uint32_t apply_tonemap = 0;
    uint32_t diffuse_model = 0;
    uint32_t pad1 = 0;
    alignas(16) std::array<LocalLightData, scene_internal::kFallbackLocalLights> local_lights {};
    alignas(16) scene_internal::CascadeUboData cascades {};
  };

  static_assert(sizeof(DeferredLightingUbo) == 2704);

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
    uint32_t sss_tex = UINT32_MAX;
    uint32_t sss_samp = UINT32_MAX;
    uint32_t ao_flags = 0;
    uint32_t sss_flags = 0;
  };

  static_assert(sizeof(DeferredLightingPush) == 112);

  struct alignas(16) ExternalGbufferUbo {
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 inv_view { 1.f };
    glm::vec4 params0 { 0.f };
    glm::vec4 params1 { 0.f };
  };

  static_assert(sizeof(ExternalGbufferUbo) == 224);

  struct ExternalGbufferPush {
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t emissive_tex = UINT32_MAX;
    uint32_t emissive_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(ExternalGbufferPush) == 40);

  struct SceneMeshPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SceneMeshPush) == 24);

} // namespace

DeferredPbrPlugin::DeferredPbrPlugin(DeferredPbrConfig config) : config_(std::move(config)) {}

std::string_view DeferredPbrPlugin::name() const {
  return "deferred_pbr";
}

std::optional<std::string_view> DeferredPbrPlugin::slot() const {
  return "main_renderer";
}

std::vector<PluginId> DeferredPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> DeferredPbrPlugin::after_slots() const {
  return { "shadow_provider", "light_culling" };
}

hierro::Status DeferredPbrPlugin::build(App& app) {
  app.world().ensure_resource<ExternalGBufferInput>();
  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status {
        auto* input = world.try_resource<ExternalGBufferInput>();
        auto* render = world.try_resource<RenderDevice>();
        if (!input || !render) {
          return hierro::Ok();
        }
        auto& graph = render->graph();
        const bool replace = input->enabled && input->replace_scene_geometry
          && graph.find_pass("external_gbuffer_inject") != nullptr;
        if (auto* gbuffer = graph.find_pass("deferred_gbuffer"); gbuffer) {
          gbuffer->set_enabled(!replace);
        }
        if (replace) {
          if (auto* phase2 = graph.find_pass("deferred_gbuffer_phase2"); phase2) {
            phase2->set_enabled(false);
          }
        }
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_cascade_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size(); ++i) {
      const auto shadow =
        graph.find_image(this->config_.shadow_input_prefix + "." + std::to_string(i));
      if (!shadow) {
        continue;
      }
      shadow_maps[shadow_cascade_count++] = *shadow;
      if (const auto extent = graph.image_extent(*shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    ImageId color_target = this->config_.target;
    bool apply_tonemap = false;
    if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
      color_target = graph.add_color_target(this->config_.hdr_format);
    } else {
      apply_tonemap = color_target == SWAPCHAIN_ID;
    }

    auto g_albedo = graph.add_color_target(Format::eR8G8B8A8Unorm);
    auto g_normal = graph.add_color_target(Format::eR16G16B16A16F);
    auto g_emissive = graph.add_color_target(Format::eR16G16B16A16F);
    auto depth = graph.add_depth_target(Format::eD32Sfloat);
    graph.bind_image(this->config_.color_output_name, color_target);
    graph.bind_image(this->config_.depth_output_name, depth);
    graph.bind_image(std::string(graph_slots::kGBufferAlbedo), g_albedo);
    graph.bind_image(std::string(graph_slots::kGBufferNormal), g_normal);
    graph.bind_image(std::string(graph_slots::kGBufferMaterial), g_emissive);

    auto& gbuffer = graph.add_pass("deferred_gbuffer");
    gbuffer.write_color(ColorAttachment { g_albedo, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_normal, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_emissive, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write(depth)
      .clear_depth(1.f);
    RETURN_IF_ERROR(gbuffer.attach_pipeline(
      this->config_.gbuffer_shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .fragment_entry = "fragMain",
      }
    ));
    ASSIGN_OR_RETURN(
      auto* gbuffer_mask_pipeline,
      gbuffer.create_pipeline(
        this->config_.gbuffer_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .fragment_entry = "fragMaskMain",
        }
      )
    );
    auto& gbuffer_phase2 = graph.add_pass("deferred_gbuffer_phase2");
    gbuffer_phase2.write_color(ColorAttachment { g_albedo, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_normal, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_emissive, LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } })
      .write_depth(DepthAttachment { depth, LoadOp::eLoad, 1.f, 0 });
    RETURN_IF_ERROR(gbuffer_phase2.attach_pipeline(
      this->config_.gbuffer_shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .fragment_entry = "fragMain",
      }
    ));
    ASSIGN_OR_RETURN(
      auto* gbuffer_phase2_mask_pipeline,
      gbuffer_phase2.create_pipeline(
        this->config_.gbuffer_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .fragment_entry = "fragMaskMain",
        }
      )
    );
    gbuffer_phase2.set_enabled(false);

    const auto draw_gbuffer =
      [world_ptr,
       gbuffer_mask_pipeline,
       gbuffer_phase2_mask_pipeline](RenderContext& ctx, bool phase2) -> hierro::Status {
      const auto& camera = world_ptr->resource<FrameCamera>();
      const auto& draws = world_ptr->resource<FrameDraws>();
      const auto& visible_draws = world_ptr->resource<VisibleDraws>();
      const auto* indirect = world_ptr->try_resource<GpuIndirectDraws>();
      const bool use_indirect = indirect && indirect->active && indirect->max_draws > 0;
      const Buffer* commands = nullptr;
      if (use_indirect) {
        commands = phase2 ? indirect->phase2_commands : indirect->phase1_commands;
      }
      if (phase2 && !commands) {
        return hierro::Ok();
      }
      const auto draw_batch = [&](bool masked) -> hierro::Status {
        for (const uint32_t draw_index : visible_draws.visible) {
          if (draw_index >= draws.items.size()) {
            continue;
          }
          const auto& draw = draws.items[draw_index];
          if (
            draw.alpha_mode == AlphaMode::Blend || (draw.alpha_mode == AlphaMode::Mask) != masked
          ) {
            continue;
          }
          DeferredGbufferUbo ubo;
          ubo.model = draw.model;
          ubo.view = camera.view;
          ubo.proj = camera.proj;
          ubo.normal_matrix = draw.normal_matrix;
          ubo.base_color = draw.base_color;
          ubo.emissive = glm::vec4(draw.emissive, 0.f);
          ubo.color_tint = draw.color_tint;
          ubo.emissive_add = draw.emissive_add;
          ubo.material_params = glm::vec4(
            draw.normal_scale,
            draw.albedo.image != UINT32_MAX && draw.albedo.sampler != UINT32_MAX ? 1.f : 0.f,
            draw.metallic_roughness.image != UINT32_MAX
                && draw.metallic_roughness.sampler != UINT32_MAX
              ? 1.f
              : 0.f,
            draw.normal_map.image != UINT32_MAX && draw.normal_map.sampler != UINT32_MAX ? 1.f : 0.f
          );
          ubo.albedo_tex = draw.albedo.image;
          ubo.albedo_samp = draw.albedo.sampler;
          ubo.mr_tex = draw.metallic_roughness.image;
          ubo.mr_samp = draw.metallic_roughness.sampler;
          ubo.normal_tex = draw.normal_map.image;
          ubo.normal_samp = draw.normal_map.sampler;
          ubo.alpha_cutoff = draw.alpha_cutoff;
          ASSIGN_OR_RETURN(
            auto joint_matrices_address,
            scene_internal::upload_joint_matrices(ctx, draw)
          );
          ubo.skinning_valid = draw.mesh.skin_weights != 0 && joint_matrices_address != 0
              && !draw.joint_matrices.empty()
            ? 1u
            : 0u;
          ubo.skin_weights_address = draw.mesh.skin_weights;
          ubo.joint_matrices_address = joint_matrices_address;
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          if (commands && draw_index < indirect->max_draws) {
            ctx.draw_indirect(*commands, uint64_t(draw_index) * sizeof(DrawIndirectCommand), 1);
          } else if (!phase2) {
            ctx.draw(draw.mesh.index_count);
          }
        }
        return hierro::Ok();
      };

      RETURN_IF_ERROR(draw_batch(false));
      bool has_masked = false;
      for (const uint32_t draw_index : visible_draws.visible) {
        if (
          draw_index < draws.items.size() && draws.items[draw_index].alpha_mode == AlphaMode::Mask
        ) {
          has_masked = true;
          break;
        }
      }
      if (has_masked) {
        RETURN_IF_ERROR(
          ctx.bind_pipeline(phase2 ? gbuffer_phase2_mask_pipeline : gbuffer_mask_pipeline)
        );
        RETURN_IF_ERROR(draw_batch(true));
      }
      return hierro::Ok();
    };

    gbuffer.on_execute([draw_gbuffer](RenderContext& ctx) -> hierro::Status {
      return draw_gbuffer(ctx, false);
    });
    gbuffer_phase2.on_execute([draw_gbuffer](RenderContext& ctx) -> hierro::Status {
      return draw_gbuffer(ctx, true);
    });

    const auto* external = world.try_resource<ExternalGBufferInput>();
    if (
      external && external->enabled && external->albedo_metallic.valid()
      && external->normal_roughness.valid() && external->depth.valid()
    ) {
      const auto external_albedo =
        graph.add_texture("scene.external_gbuffer.albedo", external->albedo_metallic);
      const auto external_normal =
        graph.add_texture("scene.external_gbuffer.normal", external->normal_roughness);
      const auto external_depth =
        graph.add_texture("scene.external_gbuffer.depth", external->depth);
      if (!external_albedo || !external_normal || !external_depth) {
        graph.add_diagnostic("external_gbuffer_inject skipped: invalid external texture handle");
      } else {
        const bool has_emissive = external->emissive_mask.valid();
        const auto external_emissive = has_emissive
          ? graph.add_texture("scene.external_gbuffer.emissive", external->emissive_mask)
          : hierro::StatusOr<ImageId>(INVALID_IMAGE_ID);
        if (has_emissive && !external_emissive) {
          graph.add_diagnostic("external_gbuffer_inject: invalid emissive texture handle");
        }
        const bool replace = external->replace_scene_geometry;
        const LoadOp color_load = replace ? LoadOp::eClear : LoadOp::eLoad;
        const LoadOp depth_load = replace ? LoadOp::eClear : LoadOp::eLoad;
        const ExternalGBufferInput input = *external;
        auto& inject = graph.add_pass("external_gbuffer_inject");
        inject.read(*external_albedo, *external_normal, *external_depth);
        if (has_emissive && external_emissive) {
          inject.read(*external_emissive);
        }
        inject.write_color(ColorAttachment { g_albedo, color_load, { 0.f, 0.f, 0.f, 0.f } })
          .write_color(ColorAttachment { g_normal, color_load, { 0.f, 0.f, 0.f, 0.f } })
          .write_color(ColorAttachment { g_emissive, color_load, { 0.f, 0.f, 0.f, 0.f } })
          .write_depth(DepthAttachment { depth, depth_load, 1.f, 0 });
        RETURN_IF_ERROR(inject.attach_pipeline(
          this->config_.external_gbuffer_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        inject.on_execute(
          [world_ptr,
           input,
           albedo = *external_albedo,
           normal = *external_normal,
           emissive = has_emissive && external_emissive ? *external_emissive : INVALID_IMAGE_ID,
           depth_image = *external_depth](RenderContext& ctx) -> hierro::Status {
            const auto& camera = world_ptr->resource<FrameCamera>();
            ASSIGN_OR_RETURN(auto albedo_sample, ctx.sampled(albedo));
            ASSIGN_OR_RETURN(auto normal_sample, ctx.sampled(normal));
            ASSIGN_OR_RETURN(auto depth_sample, ctx.sampled(depth_image));
            SampledImage emissive_sample {};
            if (emissive != INVALID_IMAGE_ID) {
              ASSIGN_OR_RETURN(emissive_sample, ctx.sampled(emissive));
            }
            ExternalGbufferUbo ubo;
            ubo.view = camera.view;
            ubo.proj = camera.proj;
            ubo.inv_view = glm::inverse(camera.view);
            ubo.params0 = glm::vec4(
              input.normal_space == ExternalNormalSpace::View ? 1.f : 0.f,
              input.normal_packed_01 ? 1.f : 0.f,
              input.depth_mode == ExternalDepthMode::LinearView ? 1.f : 0.f,
              input.depth_near
            );
            ubo.params1 = glm::vec4(
              input.depth_far,
              input.default_metallic,
              input.default_roughness,
              emissive != INVALID_IMAGE_ID ? 1.f : 0.f
            );
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(
              ExternalGbufferPush {
                albedo_sample.image,
                albedo_sample.sampler,
                normal_sample.image,
                normal_sample.sampler,
                emissive_sample.image,
                emissive_sample.sampler,
                depth_sample.image,
                depth_sample.sampler,
                ubo_address,
              }
            );
            ctx.draw(3);
            return hierro::Ok();
          }
        );
        if (replace) {
          gbuffer.set_enabled(false);
          gbuffer_phase2.set_enabled(false);
        }
      }
    }

    auto& lighting = graph.add_pass("deferred_lighting");
    const std::array<std::string_view, 5> cluster_buffer_names {
      "scene.cluster_grid",     "scene.cluster_indices",  "scene.cluster_lights.0",
      "scene.cluster_lights.1", "scene.cluster_lights.2",
    };
    for (const auto name : cluster_buffer_names) {
      if (const auto buffer = graph.find_buffer(name)) {
        lighting.read_buffer(*buffer);
      }
    }
    lighting.read(g_albedo, g_normal, g_emissive, depth);
    for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
      lighting.read(shadow_maps[i]);
    }
    lighting.write_color(
      ColorAttachment { color_target, LoadOp::eClear, this->config_.clear_color }
    );
    RETURN_IF_ERROR(lighting.attach_pipeline(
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
        const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
        ASSIGN_OR_RETURN(auto albedo, ctx.sampled(g_albedo));
        ASSIGN_OR_RETURN(auto normal, ctx.sampled(g_normal));
        ASSIGN_OR_RETURN(auto emissive, ctx.sampled(g_emissive));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        const auto& graph = world_ptr->resource<RenderDevice>().graph();
        SampledImage ao_image {};
        uint32_t ao_flags = 0;
        if (const auto image = graph.find_image(graph_slots::kAoFiltered); image) {
          ASSIGN_OR_RETURN(ao_image, ctx.sampled(*image));
          if (
            const auto* settings = world_ptr->try_resource<GtaoSettings>();
            settings && settings->enabled
          ) {
            ao_flags |= 1u;
            if (settings->multi_bounce) {
              ao_flags |= 2u;
            }
            if (settings->debug_view) {
              ao_flags |= 4u;
            }
          }
        }
        SampledImage sss_image {};
        uint32_t sss_flags = 0;
        if (const auto image = graph.find_image(graph_slots::kScreenSpaceShadow); image) {
          ASSIGN_OR_RETURN(sss_image, ctx.sampled(*image));
          if (
            const auto* settings = world_ptr->try_resource<SssSettings>();
            settings && settings->enabled
          ) {
            sss_flags |= 1u;
            if (settings->debug_view) {
              sss_flags |= 2u;
            }
          }
        }
        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
          ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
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
        ubo.sky_zenith = glm::vec4(environment.sky_zenith, 0.f);
        ubo.sky_horizon = glm::vec4(environment.sky_horizon, 0.f);
        ubo.ground_color = glm::vec4(environment.ground_color, 0.f);
        const glm::vec4 sun_direction =
          scene_internal::normalized_light_direction(lights.directional_dir);
        ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
        ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 0.f);
        ubo.ibl_intensity = environment.ibl_intensity;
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
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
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
            sss_image.image,
            sss_image.sampler,
            ao_flags,
            sss_flags,
          }
        );
        ctx.draw(3);
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
