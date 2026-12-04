#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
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
    uint32_t pad0 = 0;
  };

  static_assert(sizeof(SceneShadowUbo) == 144);

  struct ShadowPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(ShadowPush) == 24);

  glm::vec4 matrix_row(const glm::mat4& matrix, int row) {
    return glm::vec4(matrix[0][row], matrix[1][row], matrix[2][row], matrix[3][row]);
  }

  std::array<glm::vec4, 6> cascade_planes(const glm::mat4& view_proj) {
    std::array<glm::vec4, 6> planes {
      matrix_row(view_proj, 2),
      matrix_row(view_proj, 3) - matrix_row(view_proj, 2),
      matrix_row(view_proj, 3) + matrix_row(view_proj, 0),
      matrix_row(view_proj, 3) - matrix_row(view_proj, 0),
      matrix_row(view_proj, 3) + matrix_row(view_proj, 1),
      matrix_row(view_proj, 3) - matrix_row(view_proj, 1),
    };
    for (auto& plane : planes) {
      const float length = glm::length(glm::vec3(plane));
      if (length > 1e-8f) {
        plane /= length;
      }
    }
    return planes;
  }

  bool sphere_inside_planes(
    const std::array<glm::vec4, 6>& planes,
    const glm::vec3& center,
    float radius
  ) {
    for (const auto& plane : planes) {
      if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) {
        return false;
      }
    }
    return true;
  }
} // namespace

CascadedShadowPlugin::CascadedShadowPlugin(CascadedShadowConfig config) :
  config_(std::move(config)) {}

std::string_view CascadedShadowPlugin::name() const {
  return "cascaded_shadow";
}

std::optional<std::string_view> CascadedShadowPlugin::slot() const {
  return "shadow_provider";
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
  if (!camera.valid || !lights.cast_shadows) {
    return result;
  }

  const uint32_t cascade_count = std::clamp(settings.cascade_count, 1u, 4u);
  const float split_lambda = std::clamp(settings.split_lambda, 0.f, 1.f);
  const float near_z = std::max(camera.near_plane, 0.05f);
  const float shadow_distance = std::min(settings.max_distance, lights.shadow_max_distance);
  const float far_z = std::clamp(shadow_distance, near_z + 0.1f, camera.far_plane);
  const float length_sq = glm::dot(lights.directional_dir, lights.directional_dir);
  const glm::vec3 direction =
    length_sq > 0.000001f ? glm::normalize(lights.directional_dir) : glm::vec3(0.f, -1.f, 0.f);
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
  settings.cascade_count = std::clamp(this->config_.cascade_count, 1u, 4u);
  settings.split_lambda = std::clamp(this->config_.split_lambda, 0.f, 1.f);
  settings.max_distance = std::max(this->config_.max_distance, 0.1f);
  settings.cascade_blend = std::clamp(this->config_.cascade_blend, 0.f, 0.3f);
  settings.debug_cascades = this->config_.debug_cascades;
  app.world().ensure_resource<CascadedShadowSettings>(settings);
  app.world().ensure_resource<FrameShadowCascades>();

  app.add_system(Stage::RenderExtract, [this](World& world) -> hierro::Status {
    auto* camera = world.try_resource<FrameCamera>();
    auto* lights = world.try_resource<FrameLights>();
    if (!camera || !lights) {
      return hierro::Ok();
    }
    const auto& shadow_settings = world.resource<CascadedShadowSettings>();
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
      for (uint32_t i = 0; i < count; ++i) {
        const auto shadow_map =
          render->graph().find_image(this->config_.output_prefix + "." + std::to_string(i));
        if (!shadow_map) {
          continue;
        }
        if (
          const auto extent = render->graph().image_extent(*shadow_map); extent && extent->width > 0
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
    auto* world_ptr = &world;
    const uint32_t count = std::clamp(this->config_.cascade_count, 1u, 4u);
    const uint32_t base_resolution = std::max(1u, this->config_.resolution);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t resolution = this->config_.downscale_far_cascades && i > 0
        ? std::max(512u, base_resolution / 2u)
        : base_resolution;
      auto shadow_map = graph.add_depth_target(Format::eD32Sfloat, { resolution, resolution });
      graph.bind_image(this->config_.output_prefix + "." + std::to_string(i), shadow_map);
      auto& shadow_pass = graph.add_pass("mesh_shadow_" + std::to_string(i));
      shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
      RETURN_IF_ERROR(shadow_pass.attach_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eBack, .fragment_entry = "" }
      ));
      ASSIGN_OR_RETURN(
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
        const auto planes = cascade_planes(cascades->view_proj[i]);
        const auto draw_batch = [&](bool masked) -> hierro::Status {
          for (const auto& draw : draws->items) {
            if ((draw.alpha_cutoff > 0.f) != masked) {
              continue;
            }
            if (
              draw.local_bounds.valid
              && !sphere_inside_planes(planes, draw.world_sphere_center, draw.world_sphere_radius)
            ) {
              continue;
            }
            SceneShadowUbo ubo;
            ubo.model = draw.model;
            ubo.cascade_view_proj = cascades->view_proj[i];
            ubo.albedo_tex = draw.albedo.image;
            ubo.albedo_samp = draw.albedo.sampler;
            ubo.alpha_cutoff = draw.alpha_cutoff;
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(ShadowPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
            ctx.draw(draw.mesh.index_count);
          }
          return hierro::Ok();
        };
        RETURN_IF_ERROR(draw_batch(false));
        bool has_masked = false;
        for (const auto& draw : draws->items) {
          if (draw.alpha_cutoff > 0.f) {
            has_masked = true;
            break;
          }
        }
        if (has_masked) {
          RETURN_IF_ERROR(ctx.bind_pipeline(mask_pipeline));
          RETURN_IF_ERROR(draw_batch(true));
        }
        return hierro::Ok();
      });
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
