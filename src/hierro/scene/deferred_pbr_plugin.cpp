#include "hierro/scene/deferred_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_render_resources.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {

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
  return { "shadow_provider" };
}

hierro::Status DeferredPbrPlugin::build(App& app) {
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    std::array<ImageId, 4> shadow_maps {};
    uint32_t shadow_cascade_count = 0;
    uint32_t shadow_resolution = 2048;
    for (uint32_t i = 0; i < shadow_maps.size(); ++i) {
      const auto shadow =
        graph.find_image(this->config_.shadow_input_prefix + "." + std::to_string(i));
      if (!shadow) {
        continue;
      }
      shadow_maps[shadow_cascade_count++] = *shadow;
      if (shadow_cascade_count == 1) {
        if (const auto extent = graph.image_extent(*shadow); extent && extent->width > 0) {
          shadow_resolution = extent->width;
        }
      }
    }

    ImageId color_target = this->config_.target;
    bool apply_tonemap = false;
    if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
      color_target = graph.add_color_target(this->config_.hdr_format);
    } else {
      apply_tonemap = color_target == SWAPCHAIN_ID;
    }

    auto g_albedo = graph.add_color_target(Format::eR16G16B16A16F);
    auto g_normal = graph.add_color_target(Format::eR16G16B16A16F);
    auto g_emissive = graph.add_color_target(Format::eR16G16B16A16F);
    auto depth = graph.add_depth_target(Format::eD32Sfloat);
    graph.bind_image(this->config_.color_output_name, color_target);
    graph.bind_image(this->config_.depth_output_name, depth);

    auto& gbuffer = graph.add_pass("deferred_gbuffer");
    gbuffer.write_color(ColorAttachment { g_albedo, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_normal, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write_color(ColorAttachment { g_emissive, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } })
      .write(depth)
      .clear_depth(1.f);
    RETURN_IF_ERROR(gbuffer.attach_pipeline(
      this->config_.gbuffer_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eBack }
    ));
    gbuffer.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      const auto& frame = world_ptr->resource<FrameSceneData>();
      for (const uint32_t draw_index : frame.visible_draws) {
        if (draw_index >= frame.draws.size()) {
          continue;
        }
        const auto& draw = frame.draws[draw_index];
        detail::DeferredGbufferUbo ubo;
        ubo.model = draw.model;
        ubo.view = frame.view;
        ubo.proj = frame.proj;
        ubo.normal_matrix = glm::transpose(glm::inverse(draw.model));
        ubo.base_color = draw.base_color;
        ubo.emissive = glm::vec4(draw.emissive, 0.f);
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
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(detail::SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
        ctx.draw(draw.mesh.index_count);
      }
      return hierro::Ok();
    });

    auto& lighting = graph.add_pass("deferred_lighting");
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
       shadow_resolution,
       apply_tonemap,
       this](RenderContext& ctx) -> hierro::Status {
        const auto& frame = world_ptr->resource<FrameSceneData>();
        ASSIGN_OR_RETURN(auto albedo, ctx.sampled(g_albedo));
        ASSIGN_OR_RETURN(auto normal, ctx.sampled(g_normal));
        ASSIGN_OR_RETURN(auto emissive, ctx.sampled(g_emissive));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
          ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
        }
        detail::DeferredLightingUbo ubo;
        ubo.inv_view_proj = glm::inverse(frame.proj * frame.view);
        ubo.view = frame.view;
        ubo.camera_pos = glm::vec4(frame.camera_pos, 1.f);
        ubo.light_dir = detail::normalized_light_direction(frame.light_dir);
        ubo.light_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
        ubo.clear_color = glm::vec4(
          this->config_.clear_color[0],
          this->config_.clear_color[1],
          this->config_.clear_color[2],
          this->config_.clear_color[3]
        );
        ubo.sky_zenith = glm::vec4(frame.environment.sky_zenith, 0.f);
        ubo.sky_horizon = glm::vec4(frame.environment.sky_horizon, 0.f);
        ubo.ground_color = glm::vec4(frame.environment.ground_color, 0.f);
        const glm::vec4 sun_direction = detail::normalized_light_direction(frame.light_dir);
        ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
        ubo.sun_color = glm::vec4(frame.light_color * frame.light_intensity, 0.f);
        ubo.ibl_intensity = frame.environment.ibl_intensity;
        ubo.shadow_bias = frame.shadow_bias;
        ubo.shadow_texel = 1.f / float(shadow_resolution);
        ubo.use_shadow = 0;
        ubo.point_light_count = std::min(frame.point_light_count, FrameSceneData::kMaxPointLights);
        for (uint32_t i = 0; i < ubo.point_light_count; ++i) {
          ubo.point_lights[i] = frame.point_lights[i];
        }
        ubo.apply_tonemap = apply_tonemap ? 1u : 0u;
        ubo.cascades.count =
          frame.cast_shadows ? std::min(shadow_cascade_count, frame.shadow_cascade_count) : 0u;
        ubo.cascades.blend = frame.shadow_cascade_blend;
        ubo.cascades.debug = frame.debug_shadow_cascades ? 1u : 0u;
        ubo.cascades.inv_resolution = 1.f / float(shadow_resolution);
        const float base_texel = std::max(frame.cascade_world_texel[0], 1e-6f);
        for (uint32_t i = 0; i < ubo.cascades.count && i < 4; ++i) {
          ubo.cascades.view_proj[i] = frame.cascade_view_proj[i];
          ubo.cascades.splits[i] = frame.cascade_split_depths[i];
          ubo.cascades.texel_scale[i] = frame.cascade_world_texel[i] / base_texel;
          ubo.cascades.shadow_tex[i] = shadows[i].image;
          ubo.cascades.shadow_samp[i] = shadows[i].sampler;
        }
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          detail::DeferredLightingPush {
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
