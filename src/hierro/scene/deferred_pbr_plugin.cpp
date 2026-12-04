#include "hierro/scene/deferred_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) CascadeData {
    std::array<glm::mat4, FrameShadowCascades::kMaxCascades> view_proj {};
    std::array<float, FrameShadowCascades::kMaxCascades> splits {};
    std::array<float, FrameShadowCascades::kMaxCascades> texel_scale {};
    std::array<float, FrameShadowCascades::kMaxCascades> inv_resolution {};
    std::array<uint32_t, FrameShadowCascades::kMaxCascades> shadow_tex { UINT32_MAX,
                                                                         UINT32_MAX,
                                                                         UINT32_MAX,
                                                                         UINT32_MAX };
    std::array<uint32_t, FrameShadowCascades::kMaxCascades> shadow_samp { UINT32_MAX,
                                                                          UINT32_MAX,
                                                                          UINT32_MAX,
                                                                          UINT32_MAX };
    uint32_t count = 0;
    float blend = 0.1f;
    uint32_t debug = 0;
  };

  static_assert(sizeof(CascadeData) == 352);

  struct alignas(16) DeferredGbufferUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 material_params { 0.f };
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    float alpha_cutoff = 0.f;
    uint32_t pad1 = 0;
  };

  static_assert(sizeof(DeferredGbufferUbo) == 336);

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
    uint32_t point_light_count = 0;
    uint32_t apply_tonemap = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    alignas(16) std::array<PointLightData, FrameLights::kMaxPointLights> point_lights {};
    alignas(16) CascadeData cascades {};
  };

  static_assert(sizeof(DeferredLightingUbo) == 912);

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
  };

  static_assert(sizeof(DeferredLightingPush) == 48);

  struct SceneMeshPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SceneMeshPush) == 24);

  glm::vec4 normalized_light_direction(const glm::vec3& direction) {
    const float length_sq = glm::dot(direction, direction);
    const glm::vec3 value =
      length_sq > 0.000001f ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
    return glm::vec4(value, 0.f);
  }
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

    auto g_albedo = graph.add_color_target(Format::eR16G16B16A16F);
    auto g_normal = graph.add_color_target(Format::eR16G16B16A16F);
    auto g_emissive = graph.add_color_target(Format::eR16G16B16A16F);
    auto depth = graph.add_depth_target(Format::eD32Sfloat);
    graph.bind_image(this->config_.color_output_name, color_target);
    graph.bind_image(this->config_.depth_output_name, depth);
    graph.bind_image("scene.g_albedo", g_albedo);
    graph.bind_image("scene.g_normal", g_normal);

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
    gbuffer.on_execute([world_ptr, gbuffer_mask_pipeline](RenderContext& ctx) -> hierro::Status {
      const auto& camera = world_ptr->resource<FrameCamera>();
      const auto& draws = world_ptr->resource<FrameDraws>();
      const auto& visible_draws = world_ptr->resource<VisibleDraws>();
      const auto draw_batch = [&](bool masked) -> hierro::Status {
        for (const uint32_t draw_index : visible_draws.visible) {
          if (draw_index >= draws.items.size()) {
            continue;
          }
          const auto& draw = draws.items[draw_index];
          if ((draw.alpha_cutoff > 0.f) != masked) {
            continue;
          }
          DeferredGbufferUbo ubo;
          ubo.model = draw.model;
          ubo.view = camera.view;
          ubo.proj = camera.proj;
          ubo.normal_matrix = draw.normal_matrix;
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
          ubo.alpha_cutoff = draw.alpha_cutoff;
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          ctx.draw(draw.mesh.index_count);
        }
        return hierro::Ok();
      };
      RETURN_IF_ERROR(draw_batch(false));
      bool has_masked = false;
      for (const uint32_t draw_index : visible_draws.visible) {
        if (draw_index < draws.items.size() && draws.items[draw_index].alpha_cutoff > 0.f) {
          has_masked = true;
          break;
        }
      }
      if (has_masked) {
        RETURN_IF_ERROR(ctx.bind_pipeline(gbuffer_mask_pipeline));
        RETURN_IF_ERROR(draw_batch(true));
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
        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
          ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
        }
        DeferredLightingUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
        ubo.view = camera.view;
        ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        ubo.light_dir = normalized_light_direction(lights.directional_dir);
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
        const glm::vec4 sun_direction = normalized_light_direction(lights.directional_dir);
        ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
        ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 0.f);
        ubo.ibl_intensity = environment.ibl_intensity;
        ubo.shadow_bias = lights.shadow_bias;
        ubo.shadow_texel = 1.f / float(std::max(shadow_resolutions[0], 1u));
        ubo.use_shadow = 0;
        ubo.point_light_count = std::min(lights.point_light_count, FrameLights::kMaxPointLights);
        for (uint32_t i = 0; i < ubo.point_light_count; ++i) {
          ubo.point_lights[i] = lights.point_lights[i];
        }
        ubo.apply_tonemap = apply_tonemap ? 1u : 0u;
        const uint32_t active_cascades =
          cascades && lights.cast_shadows ? std::min(shadow_cascade_count, cascades->count) : 0u;
        ubo.cascades.count = active_cascades;
        if (cascades) {
          ubo.cascades.blend = cascades->blend;
          ubo.cascades.debug = cascades->debug ? 1u : 0u;
          const float base_texel = std::max(cascades->world_texel[0], 1e-6f);
          for (uint32_t i = 0; i < active_cascades && i < 4; ++i) {
            ubo.cascades.view_proj[i] = cascades->view_proj[i];
            ubo.cascades.splits[i] = cascades->split_depths[i];
            ubo.cascades.texel_scale[i] = cascades->world_texel[i] / base_texel;
            ubo.cascades.inv_resolution[i] = 1.f / float(std::max(shadow_resolutions[i], 1u));
            ubo.cascades.shadow_tex[i] = shadows[i].image;
            ubo.cascades.shadow_samp[i] = shadows[i].sampler;
          }
        }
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
