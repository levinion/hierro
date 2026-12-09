#include "hierro/scene/extract.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/core/change_tracking.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/environment_map.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/render/geometry.hpp"
#include "hierro/render/texture.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <memory>
#include <optional>
#include <utility>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace hierro {

hierro::Status
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio) {
  const bool has_transform_tracker =
    registry.ctx().contains<std::unique_ptr<ChangeTracker<Transform>>>();
  const auto missing_world_transforms = registry.view<Transform>(entt::exclude<WorldTransform>);
  if (
    !has_transform_tracker || missing_world_transforms.begin() != missing_world_transforms.end()
  ) {
    update_world_transforms(registry);
  }

  std::optional<entt::entity> primary_camera;
  int32_t primary_order = 0;
  for (auto entity : registry.view<const Camera>()) {
    const auto& candidate = registry.get<Camera>(entity);
    if (!candidate.active || candidate.target.kind != CameraTargetKind::PrimaryWindow) {
      continue;
    }
    if (!primary_camera || candidate.order < primary_order) {
      primary_camera = entity;
      primary_order = candidate.order;
    }
  }
  if (!primary_camera) {
    return hierro::FailedPrecondition("extract_scene: no active primary Camera");
  }
  const entt::entity camera_entity = *primary_camera;
  if (!registry.all_of<WorldTransform>(camera_entity)) {
    return hierro::FailedPrecondition("extract_scene: active Camera has no WorldTransform");
  }

  const auto& camera = registry.get<Camera>(camera_entity);
  const auto camera_world = registry.get<WorldTransform>(camera_entity).matrix;
  const float safe_aspect = aspect_ratio > 0.f ? aspect_ratio : 1.f;
  FrameCamera frame_camera;
  frame_camera.view = glm::inverse(camera_world);
  frame_camera.camera_world = camera_world;
  frame_camera.camera_pos = glm::vec3(camera_world[3]);
  frame_camera.fov_y_deg = camera.fov_y_deg;
  frame_camera.near_plane = camera.near_plane;
  frame_camera.far_plane = camera.far_plane;
  frame_camera.aspect_ratio = safe_aspect;
  frame_camera.proj_unjittered = camera.projection_matrix(safe_aspect);
  frame_camera.proj = frame_camera.proj_unjittered;
  frame_camera.view_proj_unjittered = frame_camera.proj_unjittered * frame_camera.view;
  frame_camera.valid = true;
  frame_camera.entity = camera_entity;
  frame_camera.layers = camera.layers;
  registry.ctx().insert_or_assign<FrameCamera>(std::move(frame_camera));

  const auto resolve_environment_map = [&](entt::entity entity) -> FrameEnvironmentMap {
    FrameEnvironmentMap result;
    const auto* component = registry.try_get<EnvironmentMap>(entity);
    if (!component || !component->asset.valid()) {
      return result;
    }
    const auto* assets = registry.ctx().find<Assets<EnvironmentMapAsset>>();
    const auto* asset = assets ? assets->get(component->asset) : nullptr;
    if (!asset || !asset->cubemap.valid()) {
      return result;
    }
    auto* texture = resources.get(asset->cubemap);
    if (!texture) {
      return result;
    }
    auto handles = texture->handles();
    if (!handles) {
      return result;
    }
    result.cubemap = *handles;
    result.sh_irradiance = asset->sh_irradiance;
    result.max_mip = float(asset->mip_levels > 0 ? asset->mip_levels - 1u : 0u);
    result.intensity = component->intensity;
    result.rotation = glm::vec4(
      std::cos(component->rotation_radians),
      std::sin(component->rotation_radians),
      0.f,
      0.f
    );
    result.valid = true;
    return result;
  };

  auto primary_environment_map = resolve_environment_map(camera_entity);
  registry.ctx().insert_or_assign<FrameEnvironmentMap>(std::move(primary_environment_map));

  FrameSecondaryCameras secondary_cameras;
  for (auto entity : registry.view<const Camera>()) {
    const auto& secondary_camera = registry.get<Camera>(entity);
    if (
      !secondary_camera.active || secondary_camera.target.kind != CameraTargetKind::Image
      || secondary_camera.target.image_name.empty()
    ) {
      continue;
    }
    if (!registry.all_of<WorldTransform>(entity)) {
      continue;
    }
    const auto& world = registry.get<WorldTransform>(entity).matrix;
    const float width = float(std::max(secondary_camera.target.extent.width, 1u));
    const float height = float(std::max(secondary_camera.target.extent.height, 1u));
    const float secondary_aspect = width / height;
    SecondaryCameraFrame frame;
    frame.entity_id = static_cast<uint32_t>(entt::to_integral(entity));
    frame.order = secondary_camera.order;
    frame.image_name = secondary_camera.target.image_name;
    frame.extent = secondary_camera.target.extent;
    frame.format = secondary_camera.target.format;
    frame.clear_color = secondary_camera.clear_color;
    frame.view = glm::inverse(world);
    frame.proj = secondary_camera.projection_matrix(secondary_aspect);
    frame.camera_pos = glm::vec3(world[3]);
    frame.fov_y_deg = secondary_camera.fov_y_deg;
    frame.near_plane = secondary_camera.near_plane;
    frame.far_plane = secondary_camera.far_plane;
    frame.aspect_ratio = secondary_aspect;
    frame.layers = secondary_camera.layers;
    frame.environment = resolve_environment_map(entity);
    secondary_cameras.cameras.push_back(std::move(frame));
  }
  std::stable_sort(
    secondary_cameras.cameras.begin(),
    secondary_cameras.cameras.end(),
    [](const SecondaryCameraFrame& a, const SecondaryCameraFrame& b) { return a.order < b.order; }
  );
  registry.ctx().insert_or_assign<FrameSecondaryCameras>(std::move(secondary_cameras));

  const auto entity_visible = [&](entt::entity entity) {
    if (const auto* inherited = registry.try_get<InheritedVisibility>(entity); inherited) {
      return inherited->visible;
    }
    if (const auto* visibility = registry.try_get<Visibility>(entity); visibility) {
      return *visibility != Visibility::Hidden;
    }
    return true;
  };

  FrameLights frame_lights;
  for (auto entity : registry.view<const DirectionalLight>()) {
    if (!entity_visible(entity)) {
      continue;
    }
    const auto& light = registry.get<DirectionalLight>(entity);
    glm::vec3 direction = light.direction;
    if (const auto* world = registry.try_get<WorldTransform>(entity); world) {
      const glm::vec3 forward = glm::mat3(world->matrix) * glm::vec3(0.f, 0.f, -1.f);
      const float length = glm::length(forward);
      if (length > 1e-6f) {
        direction = forward / length;
      }
    }
    frame_lights.directional_dir = direction;
    frame_lights.directional_color = light.color;
    frame_lights.directional_intensity = light.intensity;
    frame_lights.cast_shadows = light.cast_shadows;
    frame_lights.shadow_bias = light.shadow_bias;
    frame_lights.shadow_max_distance = light.shadow_max_distance;
    break;
  }
  frame_lights.local_lights.reserve(FrameLights::kMaxLocalLights);
  for (auto entity : registry.view<const WorldTransform, const PointLight>()) {
    if (!entity_visible(entity)) {
      continue;
    }
    if (frame_lights.local_lights.size() >= FrameLights::kMaxLocalLights) {
      break;
    }
    const auto& light = registry.get<PointLight>(entity);
    const auto& world = registry.get<WorldTransform>(entity);
    const auto& position = world.matrix[3];
    frame_lights.local_lights.push_back(
      LocalLightData {
        glm::vec4(position.x, position.y, position.z, light.range),
        glm::vec4(light.color, light.intensity),
        glm::vec4(0.f),
        glm::vec4(0.f),
      }
    );
  }
  for (auto entity : registry.view<const WorldTransform, const SpotLight>()) {
    if (!entity_visible(entity)) {
      continue;
    }
    if (frame_lights.local_lights.size() >= FrameLights::kMaxLocalLights) {
      break;
    }
    const auto& light = registry.get<SpotLight>(entity);
    const auto& world = registry.get<WorldTransform>(entity);
    const auto& position = world.matrix[3];
    const glm::vec3 forward_unscaled = glm::mat3(world.matrix) * glm::vec3(0.f, 0.f, -1.f);
    const glm::vec3 forward = glm::length(forward_unscaled) > 1e-6f
      ? glm::normalize(forward_unscaled)
      : glm::vec3(0.f, 0.f, -1.f);
    const float inner_deg = glm::clamp(light.inner_cone_deg, 0.f, 89.9f);
    const float outer_deg = glm::clamp(light.outer_cone_deg, inner_deg, 89.9f);
    const float inner = glm::cos(glm::radians(inner_deg));
    const float outer = glm::cos(glm::radians(outer_deg));
    frame_lights.local_lights.push_back(
      LocalLightData {
        glm::vec4(position.x, position.y, position.z, light.range),
        glm::vec4(light.color, light.intensity),
        glm::vec4(forward, inner),
        glm::vec4(1.f, outer, 0.f, 0.f),
      }
    );
  }
  registry.ctx().insert_or_assign<FrameLights>(std::move(frame_lights));

  const auto* materials = registry.ctx().find<Assets<StandardMaterial>>();
  const auto* texture_assets = registry.ctx().find<Assets<TextureAsset>>();
  const auto resolve_texture = [&](TextureHandle handle) -> hierro::StatusOr<SampledImage> {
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
  const auto resolve_material_texture =
    [&](Handle<TextureAsset> handle) -> hierro::StatusOr<SampledImage> {
    if (!handle.valid()) {
      return SampledImage {};
    }
    const auto* asset = texture_assets ? texture_assets->get(handle) : nullptr;
    return resolve_texture(asset ? asset->handle : TextureHandle {});
  };

  FrameDraws frame_draws;
  auto view = registry.view<const WorldTransform, const MeshRenderer>();
  for (auto entity : view) {
    const auto& world = registry.get<WorldTransform>(entity);
    const auto& renderer = registry.get<MeshRenderer>(entity);
    if (!renderer.visible || !entity_visible(entity)) {
      continue;
    }
    const auto* mesh_assets = registry.ctx().find<Assets<MeshAsset>>();
    const auto* mesh_asset = mesh_assets ? mesh_assets->get(renderer.mesh) : nullptr;
    const auto mesh_handle = mesh_asset ? mesh_asset->handle : MeshHandle {};
    auto* mesh = resources.get(mesh_handle);
    if (!mesh) {
      continue;
    }

    DrawItem item;
    item.model = world.matrix;
    item.normal_matrix = glm::transpose(glm::inverse(item.model));
    item.mesh = mesh->address();
    item.mesh_handle = mesh_handle;
    if (const auto* skinned = registry.try_get<SkinnedMesh>(entity); skinned) {
      item.joint_matrices = skinned->joint_matrices;
    }
    item.entity_id = static_cast<uint32_t>(entt::to_integral(entity));
    ASSIGN_OR_RETURN(item.local_bounds, resources.mesh_bounds(mesh_handle));
    item.world_sphere_center =
      glm::vec3(item.model * glm::vec4(item.local_bounds.sphere_center, 1.f));
    const float max_scale = std::max(
      { glm::length(glm::vec3(item.model[0])),
        glm::length(glm::vec3(item.model[1])),
        glm::length(glm::vec3(item.model[2])) }
    );
    item.world_sphere_radius = item.local_bounds.sphere_radius * max_scale;

    const StandardMaterial fallback {};
    const StandardMaterial* material = materials ? materials->get(renderer.material) : nullptr;
    const auto& resolved = material ? *material : fallback;
    item.base_color = resolved.base_color;
    item.metallic = resolved.metallic;
    item.roughness = resolved.roughness;
    item.emissive = resolved.emissive;
    if (const auto* tint = registry.try_get<MaterialTint>(entity); tint) {
      item.color_tint = tint->color_tint;
      item.emissive_add = tint->emissive_add;
    }
    ASSIGN_OR_RETURN(item.albedo, resolve_material_texture(resolved.albedo_texture));
    ASSIGN_OR_RETURN(
      item.metallic_roughness,
      resolve_material_texture(resolved.metallic_roughness_texture)
    );
    ASSIGN_OR_RETURN(item.normal_map, resolve_material_texture(resolved.normal_texture));
    item.normal_scale = resolved.normal_scale;
    item.alpha_cutoff = resolved.alpha_cutoff;
    item.alpha_mode = resolved.alpha_mode;
    if (item.alpha_mode == AlphaMode::Opaque && item.alpha_cutoff > 0.f) {
      item.alpha_mode = AlphaMode::Mask;
    }
    if (const auto* layers = registry.try_get<RenderLayers>(entity); layers) {
      item.layers = *layers;
    }
    frame_draws.all_items.push_back(item);
    if (item.layers.intersects(frame_camera.layers)) {
      frame_draws.items.push_back(std::move(item));
    }
  }

  const size_t draw_count = frame_draws.items.size();
  registry.ctx().insert_or_assign<FrameDraws>(std::move(frame_draws));

  VisibleDraws visible;
  visible.visible.resize(draw_count);
  std::iota(visible.visible.begin(), visible.visible.end(), 0u);
  visible.occlusion_candidates = visible.visible;
  registry.ctx().insert_or_assign<VisibleDraws>(std::move(visible));
  return hierro::Ok();
}

} // namespace hierro
