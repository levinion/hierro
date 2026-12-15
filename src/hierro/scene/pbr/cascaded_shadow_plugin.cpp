#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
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
  struct alignas(16) SceneShadowUbo {
    glm::mat4 model { 1.f };
    glm::mat4 cascade_view_proj { 1.f };
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    float alpha_cutoff = 0.f;
    uint32_t skinning_valid = 0;
    uint64_t skin_weights_address = 0;
    uint64_t joint_matrices_address = 0;
  };

  static_assert(sizeof(SceneShadowUbo) == 160);

  struct ShadowPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(ShadowPush) == 24);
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

hierro::Status CascadedShadowPlugin::build(App& app) {
  CascadedShadowSettings settings;
  settings.enabled = this->config_.enabled;
  settings.cascade_count = std::clamp(this->config_.cascade_count, 1u, 4u);
  settings.split_lambda = std::clamp(this->config_.split_lambda, 0.f, 1.f);
  settings.max_distance = std::max(this->config_.max_distance, 0.1f);
  settings.cascade_blend = std::clamp(this->config_.cascade_blend, 0.f, 0.3f);
  settings.bias = std::max(this->config_.bias, 0.f);
  settings.debug_cascades = this->config_.debug_cascades;
  app.world().ensure_resource<CascadedShadowSettings>(settings);
  app.world().ensure_resource<FrameShadowCascades>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Cascaded Shadows",
      140,
      false,
      [](World& w, DebugUi& ui) {
        auto* settings = w.try_resource<CascadedShadowSettings>();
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
    );
  });

  app.add_system(Stage::RenderExtract, [this](World& world) -> hierro::Status {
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
    const uint32_t base_resolution = std::max(1u, this->config_.resolution);
    std::array<float, FrameShadowCascades::kMaxCascades> resolutions {};
    for (uint32_t i = 0; i < FrameShadowCascades::kMaxCascades; ++i) {
      uint32_t resolution = base_resolution;
      if (this->config_.downscale_far_cascades && i > 0) {
        resolution = std::max(512u, base_resolution / 2u);
      }
      resolutions[i] = static_cast<float>(resolution);
    }
    if (auto* render = world.try_resource<RenderDevice>(); render) {
      const auto& targets = world.ensure_resource<SceneTargets>();
      for (size_t i = 0; i < targets.shadow_passes.size(); ++i) {
        if (auto* pass = render->graph().pass(targets.shadow_passes[i]); pass) {
          pass->set_enabled(shadow_settings.enabled && i < count);
        }
      }
      for (uint32_t i = 0; i < count && i < targets.shadow_maps.size(); ++i) {
        const auto shadow_map = targets.shadow_maps[i];
        if (shadow_map == INVALID_IMAGE_ID) {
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
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    targets.shadow_maps.clear();
    targets.shadow_passes.clear();
    auto* world_ptr = &world;
    const uint32_t count = std::clamp(this->config_.cascade_count, 1u, 4u);
    const uint32_t base_resolution = std::max(1u, this->config_.resolution);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t resolution = this->config_.downscale_far_cascades && i > 0
        ? std::max(512u, base_resolution / 2u)
        : base_resolution;
      auto shadow_map = graph.add_depth_target(Format::eD32Sfloat, { resolution, resolution });
      graph.set_debug_name(shadow_map, "scene.shadow_map." + std::to_string(i));
      targets.shadow_maps.push_back(shadow_map);
      auto& shadow_pass = graph.add_pass("mesh_shadow_" + std::to_string(i));
      shadow_pass.set_phase(render_phases::kShadow);
      targets.shadow_passes.push_back(shadow_pass.id());
      shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
      HIERRO_RETURN_IF_ERROR(shadow_pass.attach_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eBack, .fragment_entry = "" }
      ));
      HIERRO_ASSIGN_OR_RETURN(
        auto* mask_pipeline,
        shadow_pass.create_pipeline(
          this->config_.shader_path,
          GraphicsPipelineState {
            .cull_mode = CullMode::eBack,
            .fragment_entry = "fragMaskMain",
          }
        )
      );
      shadow_pass.on_execute([world_ptr, i, mask_pipeline](RenderContext& ctx) -> hierro::Status {
        const auto* lights = world_ptr->try_resource<FrameLights>();
        const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
        const auto* draws = world_ptr->try_resource<FrameDraws>();
        if (!lights || !cascades || !draws || !lights->cast_shadows || i >= cascades->count) {
          return hierro::Ok();
        }
        const auto planes = scene_internal::extract_frustum_planes(cascades->view_proj[i]);
        const auto draw_batch = [&](bool masked) -> hierro::Status {
          for (const auto& draw : draws->items) {
            if ((draw.alpha_cutoff > 0.f) != masked) {
              continue;
            }
            if (
              draw.local_bounds.valid
              && !scene_internal::sphere_in_frustum(
                planes,
                draw.world_sphere_center,
                draw.world_sphere_radius
              )
            ) {
              continue;
            }
            SceneShadowUbo ubo;
            ubo.model = draw.model;
            ubo.cascade_view_proj = cascades->view_proj[i];
            ubo.albedo_tex = draw.albedo.image;
            ubo.albedo_samp = draw.albedo.sampler;
            ubo.alpha_cutoff = draw.alpha_cutoff;
            HIERRO_ASSIGN_OR_RETURN(
              auto joint_matrices_address,
              scene_internal::upload_joint_matrices(ctx, draw)
            );
            ubo.skinning_valid = draw.mesh.skin_weights != 0 && joint_matrices_address != 0
                && !draw.joint_matrices.empty()
              ? 1u
              : 0u;
            ubo.skin_weights_address = draw.mesh.skin_weights;
            ubo.joint_matrices_address = joint_matrices_address;
            HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(ShadowPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
            ctx.draw(draw.mesh.index_count);
          }
          return hierro::Ok();
        };
        HIERRO_RETURN_IF_ERROR(draw_batch(false));
        bool has_masked = false;
        for (const auto& draw : draws->items) {
          if (draw.alpha_mode == AlphaMode::Mask) {
            has_masked = true;
            break;
          }
        }
        if (has_masked) {
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(mask_pipeline));
          HIERRO_RETURN_IF_ERROR(draw_batch(true));
        }
        return hierro::Ok();
      });
    }
    return hierro::Ok();
  })
    .in_set<render_startup_sets::Prepare>()
    .in_set<CascadedShadowPlugin>();
  return hierro::Ok();
}

} // namespace hierro
