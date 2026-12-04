#include "hierro/scene/forward_pbr_plugin.hpp"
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
    float inv_resolution = 1.f / 2048.f;
  };

  static_assert(sizeof(CascadeData) == 336);

  struct alignas(16) SceneMeshUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 camera_pos { 0.f };
    float metallic = 0.f;
    float roughness = 0.5f;
    float shadow_bias = 0.0005f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t has_albedo = 0;
    uint32_t has_metallic_roughness = 0;
    uint32_t use_shadow = 0;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t shadow_tex = UINT32_MAX;
    uint32_t shadow_samp = UINT32_MAX;
    float shadow_pad0 = 0.f;
    float shadow_pad1 = 0.f;
    float shadow_pad2 = 0.f;
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    float ibl_intensity = 0.85f;
    float normal_scale = 1.f;
    uint32_t has_normal = 0;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t point_light_count = 0;
    uint32_t apply_tonemap = 0;
    float alpha_cutoff = 0.f;
    alignas(16) std::array<PointLightData, FrameLights::kMaxPointLights> point_lights {};
    alignas(16) CascadeData cascades {};
  };

  static_assert(sizeof(SceneMeshUbo) == 1104);
  static_assert(offsetof(SceneMeshUbo, sky_zenith) == 400);
  static_assert(offsetof(SceneMeshUbo, point_lights) == 512);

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

ForwardPbrPlugin::ForwardPbrPlugin(ForwardPbrConfig config) : config_(std::move(config)) {}

std::string_view ForwardPbrPlugin::name() const {
  return "forward_pbr";
}

std::optional<std::string_view> ForwardPbrPlugin::slot() const {
  return "main_renderer";
}

std::vector<PluginId> ForwardPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> ForwardPbrPlugin::after_slots() const {
  return { "shadow_provider" };
}

hierro::Status ForwardPbrPlugin::build(App& app) {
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

    const SampleCount actual_samples =
      render->get_renderer().clamp_sample_count(this->config_.samples);
    ImageId color_target = this->config_.target;
    ImageId msaa_color = INVALID_IMAGE_ID;
    ImageId depth = INVALID_IMAGE_ID;
    bool apply_tonemap = false;
    if (actual_samples != SampleCount::e1) {
      if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
        color_target = graph.add_color_target(this->config_.hdr_format);
        msaa_color = graph.add_color_target(this->config_.hdr_format, actual_samples);
      } else {
        const Format msaa_format = this->config_.hdr_target ? this->config_.hdr_format
          : this->config_.target == SWAPCHAIN_ID            ? Format::eB8G8R8A8Srgb
                                                            : Format::eB8G8R8A8Unorm;
        msaa_color = graph.add_color_target(msaa_format, actual_samples);
      }
      depth = graph.add_depth_target(Format::eD32Sfloat, actual_samples);
      apply_tonemap = color_target == SWAPCHAIN_ID;
    } else {
      if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
        color_target = graph.add_color_target(this->config_.hdr_format);
      } else {
        apply_tonemap = color_target == SWAPCHAIN_ID;
      }
      if (this->config_.create_depth) {
        depth = graph.add_depth_target(Format::eD32Sfloat);
      }
    }

    auto& pass = graph.add_pass("mesh_render");
    const ImageId pass_color = actual_samples != SampleCount::e1 ? msaa_color : color_target;
    pass.write_color(
      ColorAttachment {
        pass_color,
        LoadOp::eClear,
        this->config_.clear_color,
        actual_samples != SampleCount::e1 ? color_target : INVALID_IMAGE_ID,
      }
    );
    if (depth != INVALID_IMAGE_ID) {
      pass.write(depth);
    }
    for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
      pass.read(shadow_maps[i]);
    }
    graph.bind_image(this->config_.color_output_name, color_target);
    if (depth != INVALID_IMAGE_ID) {
      graph.bind_image(this->config_.depth_output_name, depth);
    }
    if (msaa_color != INVALID_IMAGE_ID) {
      graph.bind_image("scene.msaa_color", msaa_color);
    }
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .samples = actual_samples,
      }
    ));

    pass.on_execute(
      [world_ptr, shadow_maps, shadow_cascade_count, shadow_resolution, apply_tonemap](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& lights = world_ptr->resource<FrameLights>();
        const auto& draws = world_ptr->resource<FrameDraws>();
        const auto& visible_draws = world_ptr->resource<VisibleDraws>();
        const auto& environment = world_ptr->resource<Environment>();
        const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
          ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
        }
        const uint32_t active_cascades =
          cascades && lights.cast_shadows ? std::min(shadow_cascade_count, cascades->count) : 0u;
        for (const uint32_t draw_index : visible_draws.visible) {
          if (draw_index >= draws.items.size()) {
            continue;
          }
          const auto& draw = draws.items[draw_index];
          SceneMeshUbo ubo;
          ubo.model = draw.model;
          ubo.view = camera.view;
          ubo.proj = camera.proj;
          ubo.normal_matrix = glm::transpose(glm::inverse(draw.model));
          ubo.base_color = draw.base_color;
          ubo.light_dir = normalized_light_direction(lights.directional_dir);
          ubo.light_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
          ubo.emissive = glm::vec4(draw.emissive, 0.f);
          ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
          ubo.metallic = draw.metallic;
          ubo.roughness = draw.roughness;
          ubo.shadow_bias = lights.shadow_bias;
          ubo.shadow_texel = 1.f / float(shadow_resolution);
          ubo.has_albedo =
            draw.albedo.image != UINT32_MAX && draw.albedo.sampler != UINT32_MAX ? 1u : 0u;
          ubo.has_metallic_roughness = draw.metallic_roughness.image != UINT32_MAX
              && draw.metallic_roughness.sampler != UINT32_MAX
            ? 1u
            : 0u;
          ubo.use_shadow = 0;
          ubo.albedo_tex = draw.albedo.image;
          ubo.albedo_samp = draw.albedo.sampler;
          ubo.mr_tex = draw.metallic_roughness.image;
          ubo.mr_samp = draw.metallic_roughness.sampler;
          ubo.shadow_tex = shadows[0].image;
          ubo.shadow_samp = shadows[0].sampler;
          ubo.sky_zenith = glm::vec4(environment.sky_zenith, 0.f);
          ubo.sky_horizon = glm::vec4(environment.sky_horizon, 0.f);
          ubo.ground_color = glm::vec4(environment.ground_color, 0.f);
          const glm::vec4 sun_direction = normalized_light_direction(lights.directional_dir);
          ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
          ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
          ubo.ibl_intensity = environment.ibl_intensity;
          ubo.normal_scale = draw.normal_scale;
          ubo.has_normal =
            draw.normal_map.image != UINT32_MAX && draw.normal_map.sampler != UINT32_MAX ? 1u : 0u;
          ubo.normal_tex = draw.normal_map.image;
          ubo.normal_samp = draw.normal_map.sampler;
          ubo.point_light_count = std::min(lights.point_light_count, FrameLights::kMaxPointLights);
          for (uint32_t i = 0; i < ubo.point_light_count; ++i) {
            ubo.point_lights[i] = lights.point_lights[i];
          }
          ubo.apply_tonemap = apply_tonemap ? 1u : 0u;
          ubo.alpha_cutoff = draw.alpha_cutoff;
          ubo.cascades.count = active_cascades;
          if (cascades) {
            ubo.cascades.blend = cascades->blend;
            ubo.cascades.debug = cascades->debug ? 1u : 0u;
            const float base_texel = std::max(cascades->world_texel[0], 1e-6f);
            for (uint32_t i = 0; i < active_cascades && i < 4; ++i) {
              ubo.cascades.view_proj[i] = cascades->view_proj[i];
              ubo.cascades.splits[i] = cascades->split_depths[i];
              ubo.cascades.texel_scale[i] = cascades->world_texel[i] / base_texel;
              ubo.cascades.shadow_tex[i] = shadows[i].image;
              ubo.cascades.shadow_samp[i] = shadows[i].sampler;
            }
          }
          ubo.cascades.inv_resolution = 1.f / float(shadow_resolution);
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          ctx.draw(draw.mesh.index_count);
        }
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
