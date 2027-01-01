#include "hierro/scene/effects/billboard_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/spatial/transform_plugin.hpp"
#include "hierro/scene/components.hpp"
#include <cmath>
#include <glm/glm.hpp>

namespace hierro {
namespace {
  entt::entity primary_camera(const entt::registry& registry) {
    entt::entity result = entt::null;
    int32_t order = 0;
    for (auto entity : registry.view<const Camera>()) {
      const auto& camera = registry.get<Camera>(entity);
      if (!camera.active || camera.target.kind != CameraTargetKind::PrimarySurface) {
        continue;
      }
      if (result == entt::null || camera.order < order) {
        result = entity;
        order = camera.order;
      }
    }
    return result;
  }

  void update_billboards(entt::registry& registry) {
    const auto camera_entity = primary_camera(registry);
    if (
      camera_entity == entt::null || !registry.valid(camera_entity)
      || !registry.all_of<GlobalTransform>(camera_entity)
    ) {
      return;
    }
    const glm::vec3 camera_position =
      glm::vec3(registry.get<GlobalTransform>(camera_entity).matrix[3]);
    constexpr float kEpsilon = 1e-5f;
    for (auto [entity, billboard] : registry.view<Billboard>().each()) {
      if (entity == camera_entity || !registry.all_of<Transform, GlobalTransform>(entity)) {
        continue;
      }
      auto& world = registry.get<GlobalTransform>(entity).matrix;
      const glm::vec3 position = glm::vec3(world[3]);
      const glm::vec3 scale(
        glm::length(glm::vec3(world[0])),
        glm::length(glm::vec3(world[1])),
        glm::length(glm::vec3(world[2]))
      );
      glm::vec3 forward = camera_position - position;
      if (billboard.mode == BillboardMode::CylindricalY) {
        forward.y = 0.f;
      }
      if (glm::length(forward) < kEpsilon) {
        forward = glm::vec3(world[2]);
        if (billboard.mode == BillboardMode::CylindricalY) {
          forward.y = 0.f;
        }
      }
      if (glm::length(forward) < kEpsilon) {
        forward = glm::vec3(0.f, 0.f, 1.f);
      }
      forward = glm::normalize(forward);
      glm::vec3 right {};
      glm::vec3 up {};
      if (billboard.mode == BillboardMode::CylindricalY) {
        up = glm::vec3(0.f, 1.f, 0.f);
        right = glm::cross(up, forward);
      } else {
        const glm::vec3 reference = std::abs(glm::dot(forward, glm::vec3(0.f, 1.f, 0.f))) > 0.999f
          ? glm::vec3(0.f, 0.f, 1.f)
          : glm::vec3(0.f, 1.f, 0.f);
        right = glm::cross(reference, forward);
        up = glm::cross(forward, right);
      }
      if (glm::length(right) < kEpsilon || glm::length(up) < kEpsilon) {
        continue;
      }
      right = glm::normalize(right);
      up = glm::normalize(up);
      glm::mat4 result(1.f);
      result[0] = glm::vec4(right * scale.x, 0.f);
      result[1] = glm::vec4(up * scale.y, 0.f);
      result[2] = glm::vec4(forward * scale.z, 0.f);
      result[3] = glm::vec4(position, 1.f);
      world = result;
    }
  }
} // namespace

std::string_view BillboardPlugin::name() const {
  return "billboard";
}

std::vector<PluginId> BillboardPlugin::requires_plugins() const {
  return { plugin_id<TransformPlugin>() };
}

hierro::Status BillboardPlugin::build(App& app) {
  app.world().register_required<Billboard, Transform>();
  app
    .add_system(
      Stage::TransformPropagate,
      [](World& world) -> hierro::Status {
        update_billboards(world.registry());
        return hierro::Ok();
      }
    )
    .after<TransformPropagateSet>();
  return hierro::Ok();
}

} // namespace hierro
