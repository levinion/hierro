#include "hierro/scene/extract.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/core/ecs/change_tracking.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/asset/environment_map.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/render/app/geometry.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <memory>
#include <optional>
#include <utility>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace hierro {
namespace {
  bool same_sampled_image(const SampledImage& a, const SampledImage& b) {
    return a.image == b.image && a.sampler == b.sampler;
  }

  bool same_draw_item(const DrawItem& a, const DrawItem& b) {
    return a.model == b.model && a.normal_matrix == b.normal_matrix
      && a.base_color == b.base_color && a.metallic == b.metallic
      && a.roughness == b.roughness && a.emissive == b.emissive
      && a.color_tint == b.color_tint && a.emissive_add == b.emissive_add
      && a.mesh.verts == b.mesh.verts && a.mesh.indices == b.mesh.indices
      && a.mesh.index_count == b.mesh.index_count
      && a.mesh.skin_weights == b.mesh.skin_weights && a.mesh_handle == b.mesh_handle
      && a.joint_matrices == b.joint_matrices && a.entity_id == b.entity_id
      && a.local_bounds.aabb_min == b.local_bounds.aabb_min
      && a.local_bounds.aabb_max == b.local_bounds.aabb_max
      && a.local_bounds.sphere_center == b.local_bounds.sphere_center
      && a.local_bounds.sphere_radius == b.local_bounds.sphere_radius
      && a.local_bounds.valid == b.local_bounds.valid
      && a.world_sphere_center == b.world_sphere_center
      && a.world_sphere_radius == b.world_sphere_radius
      && same_sampled_image(a.albedo, b.albedo)
      && same_sampled_image(a.metallic_roughness, b.metallic_roughness)
      && same_sampled_image(a.normal_map, b.normal_map)
      && a.normal_scale == b.normal_scale && a.alpha_cutoff == b.alpha_cutoff
      && a.alpha_mode == b.alpha_mode && a.layers.mask == b.layers.mask;
  }

  bool same_draw_items(const std::vector<DrawItem>& a, const std::vector<DrawItem>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), same_draw_item);
  }
} // namespace

FrameEnvironmentMap
resolve_environment_map(entt::registry& registry, ResourceManager& resources, entt::entity entity) {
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
}

namespace {

struct PrimaryCameraInfo {
  entt::entity entity = entt::null;
  RenderLayers layers {};
};

bool is_entity_visible(const entt::registry& registry, entt::entity entity) {
  if (const auto* inherited = registry.try_get<InheritedVisibility>(entity); inherited) {
    return inherited->visible;
  }
  if (const auto* visibility = registry.try_get<Visibility>(entity); visibility) {
    return *visibility != Visibility::Hidden;
  }
  return true;
}

hierro::StatusOr<SampledImage> resolve_material_texture(
  const Assets<TextureAsset>* texture_assets,
  ResourceManager& resources,
  Handle<TextureAsset> handle
) {
  if (!handle.valid()) {
    return SampledImage {};
  }
  const auto* asset = texture_assets ? texture_assets->get(handle) : nullptr;
  const auto texture_handle = asset ? asset->handle : TextureHandle {};
  if (!texture_handle.valid()) {
    return SampledImage {};
  }
  auto* texture = resources.get(texture_handle);
  if (!texture) {
    return SampledImage {};
  }
  HIERRO_ASSIGN_OR_RETURN(auto handles, texture->handles());
  return SampledImage { handles.texture, handles.sampler };
}

hierro::StatusOr<PrimaryCameraInfo> extract_frame_views(
  entt::registry& registry,
  float aspect_ratio
) {
  std::optional<entt::entity> primary_camera;
  int32_t primary_order = 0;
  for (auto entity : registry.view<const Camera>()) {
    const auto& candidate = registry.get<Camera>(entity);
    if (!candidate.active || candidate.target.kind != CameraTargetKind::PrimarySurface) {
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
  if (!registry.all_of<GlobalTransform>(camera_entity)) {
    return hierro::FailedPrecondition("extract_scene: active Camera has no GlobalTransform");
  }

  const float safe_aspect = aspect_ratio > 0.f ? aspect_ratio : 1.f;
  FrameViews frame_views;
  for (auto entity : registry.view<const Camera>()) {
    const auto& camera = registry.get<Camera>(entity);
    if (!camera.active || !registry.all_of<GlobalTransform>(entity)) {
      continue;
    }
    if (camera.target.kind == CameraTargetKind::Image && camera.target.image_name.empty()) {
      continue;
    }
    const auto& camera_world = registry.get<GlobalTransform>(entity).matrix;
    const float view_aspect = camera.target.kind == CameraTargetKind::PrimarySurface
      ? safe_aspect
      : float(std::max(camera.target.extent.width, 1u))
        / float(std::max(camera.target.extent.height, 1u));
    FrameCamera frame_camera;
    frame_camera.view = glm::inverse(camera_world);
    frame_camera.camera_world = camera_world;
    frame_camera.camera_pos = glm::vec3(camera_world[3]);
    frame_camera.fov_y_deg = camera.fov_y_deg;
    frame_camera.near_plane = camera.near_plane;
    frame_camera.far_plane = camera.far_plane;
    frame_camera.aspect_ratio = view_aspect;
    frame_camera.proj_unjittered = camera.projection_matrix(view_aspect);
    frame_camera.proj = frame_camera.proj_unjittered;
    frame_camera.view_proj_unjittered = frame_camera.proj_unjittered * frame_camera.view;
    frame_camera.order = camera.order;
    frame_camera.target = camera.target;
    frame_camera.valid = true;
    frame_camera.entity = entity;
    frame_camera.layers = camera.layers;
    frame_views.views.push_back(std::move(frame_camera));
  }
  std::stable_sort(
    frame_views.views.begin(),
    frame_views.views.end(),
    [](const FrameCamera& a, const FrameCamera& b) { return a.order < b.order; }
  );
  const auto primary_frame = std::find_if(
    frame_views.views.begin(),
    frame_views.views.end(),
    [camera_entity](const FrameCamera& view) { return view.entity == camera_entity; }
  );
  if (primary_frame == frame_views.views.end()) {
    return hierro::Internal("extract_scene: primary camera was not extracted");
  }
  const auto primary_layers = primary_frame->layers;
  auto primary_camera_frame = *primary_frame;
  registry.ctx().insert_or_assign<FrameCamera>(std::move(primary_camera_frame));
  registry.ctx().insert_or_assign<FrameViews>(std::move(frame_views));
  return PrimaryCameraInfo { camera_entity, primary_layers };
}

FrameLights extract_frame_lights(entt::registry& registry) {
  FrameLights frame_lights;
  for (auto entity : registry.view<const DirectionalLight>()) {
    if (!is_entity_visible(registry, entity)) {
      continue;
    }
    const auto& light = registry.get<DirectionalLight>(entity);
    glm::vec3 direction = light.direction;
    if (const auto* world = registry.try_get<GlobalTransform>(entity); world) {
      const glm::vec3 transformed = glm::mat3(world->matrix) * direction;
      const float length = glm::length(transformed);
      if (length > 1e-6f) {
        direction = transformed / length;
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
  for (auto entity : registry.view<const GlobalTransform, const PointLight>()) {
    if (!is_entity_visible(registry, entity)) {
      continue;
    }
    if (frame_lights.local_lights.size() >= FrameLights::kMaxLocalLights) {
      break;
    }
    const auto& light = registry.get<PointLight>(entity);
    const auto& world = registry.get<GlobalTransform>(entity);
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
  for (auto entity : registry.view<const GlobalTransform, const SpotLight>()) {
    if (!is_entity_visible(registry, entity)) {
      continue;
    }
    if (frame_lights.local_lights.size() >= FrameLights::kMaxLocalLights) {
      break;
    }
    const auto& light = registry.get<SpotLight>(entity);
    const auto& world = registry.get<GlobalTransform>(entity);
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
  return frame_lights;
}

hierro::StatusOr<DrawItem> build_draw_item(
  const entt::registry& registry,
  ResourceManager& resources,
  const Assets<StandardMaterial>* materials,
  const Assets<TextureAsset>* texture_assets,
  entt::entity entity,
  const GlobalTransform& world,
  const MeshRenderer& renderer,
  MeshHandle mesh_handle,
  Geometry& mesh
) {
  DrawItem item;
  item.model = world.matrix;
  item.normal_matrix = glm::transpose(glm::inverse(item.model));
  item.mesh = mesh.address();
  item.mesh_handle = mesh_handle;
  if (const auto* skinned = registry.try_get<SkinnedMesh>(entity); skinned) {
    item.joint_matrices = skinned->joint_matrices;
  }
  item.entity_id = static_cast<uint32_t>(entt::to_integral(entity));
  HIERRO_ASSIGN_OR_RETURN(item.local_bounds, resources.mesh_bounds(mesh_handle));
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
  HIERRO_ASSIGN_OR_RETURN(
    item.albedo,
    resolve_material_texture(texture_assets, resources, resolved.albedo_texture)
  );
  HIERRO_ASSIGN_OR_RETURN(
    item.metallic_roughness,
    resolve_material_texture(texture_assets, resources, resolved.metallic_roughness_texture)
  );
  HIERRO_ASSIGN_OR_RETURN(
    item.normal_map,
    resolve_material_texture(texture_assets, resources, resolved.normal_texture)
  );
  item.normal_scale = resolved.normal_scale;
  item.alpha_cutoff = resolved.alpha_cutoff;
  item.alpha_mode = resolved.alpha_mode;
  if (item.alpha_mode == AlphaMode::Opaque && item.alpha_cutoff > 0.f) {
    item.alpha_mode = AlphaMode::Mask;
  }
  if (const auto* layers = registry.try_get<RenderLayers>(entity); layers) {
    item.layers = *layers;
  }
  return item;
}

hierro::StatusOr<FrameDraws> extract_frame_draws(
  entt::registry& registry,
  ResourceManager& resources,
  RenderLayers primary_layers
) {
  const auto* materials = registry.ctx().find<Assets<StandardMaterial>>();
  const auto* texture_assets = registry.ctx().find<Assets<TextureAsset>>();
  const auto* mesh_assets = registry.ctx().find<Assets<MeshAsset>>();
  FrameDraws frame_draws;
  auto view = registry.view<const GlobalTransform, const MeshRenderer>();
  for (auto entity : view) {
    const auto& world = registry.get<GlobalTransform>(entity);
    const auto& renderer = registry.get<MeshRenderer>(entity);
    if (!renderer.visible || !is_entity_visible(registry, entity)) {
      continue;
    }
    const auto* mesh_asset = mesh_assets ? mesh_assets->get(renderer.mesh) : nullptr;
    const auto mesh_handle = mesh_asset ? mesh_asset->handle : MeshHandle {};
    auto* mesh = resources.get(mesh_handle);
    if (!mesh) {
      continue;
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto item,
      build_draw_item(
        registry,
        resources,
        materials,
        texture_assets,
        entity,
        world,
        renderer,
        mesh_handle,
        *mesh
      )
    );
    frame_draws.all_items.push_back(item);
    if (item.layers.intersects(primary_layers)) {
      frame_draws.items.push_back(std::move(item));
    }
  }
  return frame_draws;
}

void commit_frame_draws(entt::registry& registry, FrameDraws frame_draws) {
  const size_t draw_count = frame_draws.items.size();
  const auto* previous = registry.ctx().find<FrameDraws>();
  const bool changed = !previous || previous->revision == 0u
    || !same_draw_items(previous->items, frame_draws.items)
    || !same_draw_items(previous->all_items, frame_draws.all_items);
  frame_draws.revision = previous
    ? (changed ? previous->revision + 1u : previous->revision)
    : 1u;
  registry.ctx().insert_or_assign<FrameDraws>(std::move(frame_draws));

  VisibleDraws visible;
  visible.visible.resize(draw_count);
  std::iota(visible.visible.begin(), visible.visible.end(), 0u);
  visible.occlusion_candidates = visible.visible;
  registry.ctx().insert_or_assign<VisibleDraws>(std::move(visible));
}

} // namespace

hierro::Status
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio) {
  const bool has_transform_tracker =
    registry.ctx().contains<std::unique_ptr<ChangeTracker<Transform>>>();
  const auto missing_global_transforms = registry.view<Transform>(entt::exclude<GlobalTransform>);
  if (
    !has_transform_tracker || missing_global_transforms.begin() != missing_global_transforms.end()
  ) {
    update_world_transforms(registry);
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto primary_camera,
    extract_frame_views(registry, aspect_ratio)
  );
  registry.ctx().insert_or_assign<FrameEnvironmentMap>(
    resolve_environment_map(registry, resources, primary_camera.entity)
  );
  FrameLights frame_lights = extract_frame_lights(registry);
  registry.ctx().insert_or_assign<FrameLights>(std::move(frame_lights));
  HIERRO_ASSIGN_OR_RETURN(
    auto frame_draws,
    extract_frame_draws(registry, resources, primary_camera.layers)
  );
  commit_frame_draws(registry, std::move(frame_draws));
  return hierro::Ok();
}

} // namespace hierro
