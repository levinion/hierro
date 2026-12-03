#include "hierro/scene/extract.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/texture.hpp"
#include <glm/gtc/matrix_inverse.hpp>

namespace hierro {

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
  data.proj = camera.projection(aspect_ratio);
  data.camera_pos = glm::vec3(camera_world[3]);

  for (auto entity : registry.view<const DirectionalLight>()) {
    const auto& light = registry.get<DirectionalLight>(entity);
    data.light_dir = light.direction;
    data.light_color = light.color;
    data.light_intensity = light.intensity;
    break;
  }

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
    item.base_color = renderer.base_color;
    item.mesh = mesh->address();
    if (renderer.albedo.valid()) {
      if (auto* texture = resources.get(renderer.albedo)) {
        ASSIGN_OR_RETURN(auto handles, texture->handles());
        item.albedo = SampledImage { handles.texture, handles.sampler };
      }
    }
    data.draws.push_back(item);
  }
  return data;
}

hierro::StatusOr<FrameSceneData>
extract_scene(Scene& scene, ResourceManager& resources, float aspect_ratio) {
  return extract_scene(scene.registry(), resources, aspect_ratio);
}

} // namespace hierro
