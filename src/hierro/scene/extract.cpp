#include "hierro/scene/extract.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/render/geometry.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace hierro {
namespace {
  float halton(uint64_t index, uint32_t base) {
    float result = 0.f;
    float fraction = 1.f / float(base);
    while (index > 0) {
      result += fraction * float(index % base);
      index /= base;
      fraction /= float(base);
    }
    return result;
  }
} // namespace

hierro::StatusOr<FrameSceneData>
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio) {
  update_world_transforms(registry);

  entt::entity camera_entity = entt::null;
  for (auto entity : registry.view<const Camera>()) {
    if (registry.get<Camera>(entity).active) {
      camera_entity = entity;
      break;
    }
  }
  if (camera_entity == entt::null) {
    return hierro::FailedPrecondition("extract_scene: no active Camera");
  }
  if (!registry.all_of<WorldTransform>(camera_entity)) {
    return hierro::FailedPrecondition("extract_scene: active Camera has no WorldTransform");
  }

  FrameSceneData data;
  const auto& camera = registry.get<Camera>(camera_entity);
  const auto camera_world = registry.get<WorldTransform>(camera_entity).matrix;
  data.view = glm::inverse(camera_world);
  data.camera_pos = glm::vec3(camera_world[3]);
  const auto* previous = registry.ctx().find<FrameSceneData>();
  data.enable_jitter = previous ? previous->enable_jitter : false;
  data.frame_index = previous ? previous->frame_index + 1 : 0;
  data.proj_unjittered = camera.projection(aspect_ratio);
  data.view_proj_unjittered = data.proj_unjittered * data.view;
  data.prev_view_proj_unjittered =
    previous ? previous->view_proj_unjittered : data.view_proj_unjittered;
  data.history_valid = previous && previous->history_valid;
  data.proj = data.proj_unjittered;
  data.jitter_ndc = glm::vec2(0.f);
  if (data.enable_jitter) {
    const uint32_t sample_index = static_cast<uint32_t>(data.frame_index % 16) + 1;
    const float jitter_x = halton(sample_index, 2) - 0.5f;
    const float jitter_y = halton(sample_index, 3) - 0.5f;
    glm::vec2 viewport(800.f, 600.f);
    if (auto* render = registry.ctx().find<RenderDevice>()) {
      const auto extent = render->get_renderer().get_extent();
      if (extent.width > 0 && extent.height > 0) {
        viewport = glm::vec2(float(extent.width), float(extent.height));
      }
    }
    data.jitter_ndc = glm::vec2(jitter_x * 2.f / viewport.x, jitter_y * 2.f / viewport.y);
    data.proj[2][0] += data.jitter_ndc.x;
    data.proj[2][1] += data.jitter_ndc.y;
  }
  if (const auto* environment = registry.ctx().find<Environment>()) {
    data.environment = *environment;
  }

  for (auto entity : registry.view<const DirectionalLight>()) {
    const auto& light = registry.get<DirectionalLight>(entity);
    data.light_dir = light.direction;
    data.light_color = light.color;
    data.light_intensity = light.intensity;
    data.cast_shadows = light.cast_shadows;
    data.shadow_bias = light.shadow_bias;
    if (!light.cast_shadows) {
      break;
    }
    CascadedShadowSettings settings;
    if (const auto* active = registry.ctx().find<CascadedShadowSettings>()) {
      settings = *active;
    }
    const uint32_t cascade_count = std::clamp(settings.cascade_count, 1u, 4u);
    const float split_lambda = std::clamp(settings.split_lambda, 0.f, 1.f);
    const float near_z = std::max(camera.near_plane, 0.05f);
    const float shadow_distance = std::min(settings.max_distance, light.shadow_max_distance);
    const float far_z = std::clamp(shadow_distance, near_z + 0.1f, camera.far_plane);
    float shadow_resolution = 2048.f;
    if (auto* render = registry.ctx().find<RenderDevice>()) {
      auto& graph = render->graph();
      if (const auto shadow_id = graph.find_image("scene.shadow_map.0")) {
        if (const auto extent = graph.image_extent(*shadow_id); extent && extent->width > 0) {
          shadow_resolution = float(extent->width);
        }
      }
    }

    const float length_sq = glm::dot(light.direction, light.direction);
    const glm::vec3 direction =
      length_sq > 0.000001f ? glm::normalize(light.direction) : glm::vec3(0.f, -1.f, 0.f);
    const glm::vec3 up = std::abs(glm::dot(direction, glm::vec3(0.f, 1.f, 0.f))) > 0.99f
      ? glm::vec3(0.f, 0.f, 1.f)
      : glm::vec3(0.f, 1.f, 0.f);
    const float tan_half_fov = std::tan(glm::radians(camera.fov_y_deg) * 0.5f);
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
        const float w = h * aspect_ratio;
        for (float y : { -h, h }) {
          for (float x : { -w, w }) {
            corners[corner_index++] = glm::vec3(camera_world * glm::vec4(x, y, -depth, 1.f));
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

      const float texel_world = (2.f * radius) / shadow_resolution;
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
      data.cascade_view_proj[i] = light_projection * glm::lookAt(light_pos, snapped_center, up);
      data.cascade_split_depths[i] = split_far;
      data.cascade_world_texel[i] = texel_world;
    }
    data.shadow_cascade_count = cascade_count;
    data.shadow_cascade_blend = std::clamp(settings.cascade_blend, 0.f, 0.3f);
    data.debug_shadow_cascades = settings.debug_cascades;
    break;
  }

  for (auto entity : registry.view<const WorldTransform, const PointLight>()) {
    if (data.point_light_count >= FrameSceneData::kMaxPointLights) {
      break;
    }
    const auto& light = registry.get<PointLight>(entity);
    const auto& world = registry.get<WorldTransform>(entity);
    const auto& position = world.matrix[3];
    data.point_lights[data.point_light_count] = PointLightData {
      glm::vec4(position.x, position.y, position.z, light.range),
      glm::vec4(light.color, light.intensity),
    };
    ++data.point_light_count;
  }

  const auto* materials = registry.ctx().find<Assets<StandardMaterial>>();
  auto resolve_texture = [&](TextureHandle handle) -> hierro::StatusOr<SampledImage> {
    if (!handle.valid()) {
      return SampledImage {};
    }
    auto* texture = resources.get(handle);
    if (!texture) {
      return SampledImage {};
    }
    ASSIGN_OR_RETURN(auto handles, texture->handles());
    return SampledImage { handles.texture, handles.sampler };
  };

  auto view = registry.view<const WorldTransform, const MeshRenderer>();
  for (auto entity : view) {
    const auto& world = registry.get<WorldTransform>(entity);
    const auto& renderer = registry.get<MeshRenderer>(entity);
    if (!renderer.visible) {
      continue;
    }
    auto* mesh = resources.get(renderer.mesh);
    if (!mesh) {
      continue;
    }

    DrawItem item;
    item.model = world.matrix;
    item.mesh = mesh->address();
    item.entity_id = static_cast<uint32_t>(entt::to_integral(entity));
    ASSIGN_OR_RETURN(item.local_bounds, resources.mesh_bounds(renderer.mesh));
    item.world_sphere_center =
      glm::vec3(item.model * glm::vec4(item.local_bounds.sphere_center, 1.f));
    const float max_scale = std::max(
      { glm::length(glm::vec3(item.model[0])),
        glm::length(glm::vec3(item.model[1])),
        glm::length(glm::vec3(item.model[2])) }
    );
    item.world_sphere_radius = item.local_bounds.sphere_radius * max_scale;

    const StandardMaterial* material = nullptr;
    if (materials && renderer.material.valid()) {
      material = materials->get(renderer.material);
    }
    if (material) {
      item.base_color = material->base_color;
      item.metallic = material->metallic;
      item.roughness = material->roughness;
      item.emissive = material->emissive;
      ASSIGN_OR_RETURN(item.albedo, resolve_texture(material->albedo_texture));
      ASSIGN_OR_RETURN(
        item.metallic_roughness,
        resolve_texture(material->metallic_roughness_texture)
      );
      ASSIGN_OR_RETURN(item.normal_map, resolve_texture(material->normal_texture));
      item.normal_scale = material->normal_scale;
    } else {
      item.base_color = renderer.base_color;
      ASSIGN_OR_RETURN(item.albedo, resolve_texture(renderer.albedo));
    }
    data.draws.push_back(item);
  }

  data.visible_draws.resize(data.draws.size());
  std::iota(data.visible_draws.begin(), data.visible_draws.end(), 0u);
  data.occlusion_candidates = data.visible_draws;
  CullingStats stats;
  stats.total_draws = static_cast<uint32_t>(data.draws.size());
  stats.visible_draws = stats.total_draws;
  registry.ctx().insert_or_assign<CullingStats>(std::move(stats));
  return data;
}

hierro::StatusOr<FrameSceneData>
extract_scene(Scene& scene, ResourceManager& resources, float aspect_ratio) {
  return extract_scene(scene.registry(), resources, aspect_ratio);
}

} // namespace hierro
