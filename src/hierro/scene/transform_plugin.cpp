#include "hierro/scene/transform_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/scene/components.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace hierro {
namespace {
  // Last local Transform observed by the propagation system. It is the
  // backstop for callers that mutate registry.get<Transform>() directly and
  // never reach World::mark_changed().
  struct TransformSnapshotState {
    std::unordered_map<entt::entity, Transform> last_local;
  };

  bool same_transform(const Transform& a, const Transform& b) {
    return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
  }

  bool has_valid_parent(const entt::registry& registry, entt::entity entity) {
    const auto* parent = registry.try_get<Parent>(entity);
    return parent && parent->entity != entt::null && registry.valid(parent->entity);
  }

  entt::entity primary_camera(const entt::registry& registry) {
    entt::entity result = entt::null;
    int32_t order = 0;
    for (auto entity : registry.view<const Camera>()) {
      const auto& camera = registry.get<Camera>(entity);
      if (!camera.active || camera.target.kind != CameraTargetKind::PrimaryWindow) {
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
      || !registry.all_of<WorldTransform>(camera_entity)
    ) {
      return;
    }
    const glm::vec3 camera_position =
      glm::vec3(registry.get<WorldTransform>(camera_entity).matrix[3]);
    constexpr float kEpsilon = 1e-5f;
    for (auto [entity, billboard] : registry.view<Billboard>().each()) {
      if (entity == camera_entity || !registry.all_of<Transform, WorldTransform>(entity)) {
        continue;
      }
      auto& world = registry.get<WorldTransform>(entity).matrix;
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

void update_world_transforms(entt::registry& registry) {
  for (auto entity : registry.view<Transform>(entt::exclude<WorldTransform>)) {
    registry.emplace<WorldTransform>(entity);
  }

  std::unordered_set<entt::entity> visiting;
  std::unordered_set<entt::entity> visited;

  std::function<glm::mat4(entt::entity)> update = [&](entt::entity entity) -> glm::mat4 {
    if (!registry.valid(entity)) {
      return glm::mat4(1.f);
    }
    if (visited.contains(entity)) {
      return registry.get<WorldTransform>(entity).matrix;
    }
    if (!registry.all_of<Transform, WorldTransform>(entity)) {
      return glm::mat4(1.f);
    }
    if (visiting.contains(entity)) {
      return glm::mat4(1.f);
    }

    visiting.insert(entity);
    const glm::mat4 local = registry.get<Transform>(entity).matrix();
    glm::mat4 world = local;
    if (const auto* parent = registry.try_get<Parent>(entity)) {
      const auto parent_entity = parent->entity;
      if (
        parent_entity != entt::null && registry.valid(parent_entity)
        && registry.all_of<Transform, WorldTransform>(parent_entity)
        && !visiting.contains(parent_entity)
      ) {
        world = update(parent_entity) * local;
      }
    }
    visiting.erase(entity);
    visited.insert(entity);
    registry.get<WorldTransform>(entity).matrix = world;
    return world;
  };

  for (auto entity : registry.view<Transform, WorldTransform>()) {
    update(entity);
  }
}

void update_world_transforms_incremental(World& world) {
  auto& registry = world.registry();
  auto& snapshots = world.ensure_resource<TransformSnapshotState>();

  // Drop snapshots whose entity lost Transform or was destroyed. EnTT entity
  // ids carry a generation, so a recycled slot never compares equal to an old
  // snapshot.
  std::erase_if(snapshots.last_local, [&](const auto& entry) {
    return !registry.valid(entry.first) || !registry.all_of<Transform>(entry.first);
  });

  std::unordered_set<entt::entity> dirty;
  for (auto entity : registry.view<Transform>()) {
    if (!registry.all_of<WorldTransform>(entity)) {
      registry.emplace<WorldTransform>(entity);
      dirty.insert(entity);
    }
    const auto& local = registry.get<Transform>(entity);
    const auto found = snapshots.last_local.find(entity);
    if (found == snapshots.last_local.end()) {
      snapshots.last_local.emplace(entity, local);
      dirty.insert(entity);
    } else if (!same_transform(found->second, local)) {
      found->second = local;
      dirty.insert(entity);
    }
  }

  auto* transform_changes = world.try_change_tracker<Transform>();
  auto* parent_changes = world.try_change_tracker<Parent>();
  if (!transform_changes || !parent_changes) {
    update_world_transforms(registry);
    return;
  }

  if (!transform_changes->any() && !parent_changes->any() && dirty.empty()) {
    return;
  }
  if (!transform_changes->removed().empty() || !parent_changes->removed().empty()) {
    update_world_transforms(registry);
    return;
  }

  dirty.insert(transform_changes->added().begin(), transform_changes->added().end());
  dirty.insert(transform_changes->changed().begin(), transform_changes->changed().end());
  dirty.insert(parent_changes->added().begin(), parent_changes->added().end());
  dirty.insert(parent_changes->changed().begin(), parent_changes->changed().end());

  // Direct Parent emplaces predate the Children cache. Fall back to the full
  // propagation path for those legacy hierarchies.
  for (auto entity : dirty) {
    if (!registry.valid(entity)) {
      continue;
    }
    const auto* parent = registry.try_get<Parent>(entity);
    if (parent && parent->entity != entt::null && registry.valid(parent->entity)) {
      if (!registry.all_of<Children>(parent->entity)) {
        update_world_transforms(registry);
        return;
      }
    }
  }
  for (auto entity : registry.view<const Parent>()) {
    const auto parent = registry.get<Parent>(entity).entity;
    if (dirty.contains(parent) && registry.valid(parent) && !registry.all_of<Children>(parent)) {
      update_world_transforms(registry);
      return;
    }
  }

  std::vector<entt::entity> closure;
  std::unordered_set<entt::entity> seen;
  std::vector<entt::entity> stack;
  for (const auto entity : dirty) {
    if (registry.valid(entity)) {
      stack.push_back(entity);
    }
  }
  while (!stack.empty()) {
    const auto entity = stack.back();
    stack.pop_back();
    if (!registry.valid(entity) || !seen.insert(entity).second) {
      continue;
    }
    closure.push_back(entity);
    if (const auto* children = registry.try_get<Children>(entity)) {
      for (const auto child : children->entities) {
        stack.push_back(child);
      }
    }
  }

  for (const auto entity : closure) {
    if (registry.valid(entity)) {
      // Reusing the full update helper is intentionally avoided here: it
      // recomputes every entity. The local lambda only walks ancestors.
      std::unordered_set<entt::entity> visiting;
      std::function<glm::mat4(entt::entity)> update = [&](entt::entity current) -> glm::mat4 {
        if (!registry.valid(current) || !registry.all_of<Transform, WorldTransform>(current)) {
          return glm::mat4(1.f);
        }
        if (visiting.contains(current)) {
          return glm::mat4(1.f);
        }
        visiting.insert(current);
        const glm::mat4 local = registry.get<Transform>(current).matrix();
        glm::mat4 result = local;
        if (
          const auto* parent = registry.try_get<Parent>(current); parent
          && parent->entity != entt::null && registry.valid(parent->entity)
          && registry.all_of<Transform, WorldTransform>(parent->entity)
        ) {
          result = update(parent->entity) * local;
        }
        visiting.erase(current);
        registry.get<WorldTransform>(current).matrix = result;
        return result;
      };
      update(entity);
    }
  }
}

void update_visibility(entt::registry& registry) {
  std::unordered_set<entt::entity> visited;

  std::function<void(entt::entity, bool)> visit = [&](entt::entity entity, bool parent_visible) {
    if (!registry.valid(entity) || !visited.insert(entity).second) {
      return;
    }
    bool own_visible = true;
    if (const auto* visibility = registry.try_get<Visibility>(entity); visibility) {
      own_visible = *visibility != Visibility::Hidden;
    }
    const bool visible = parent_visible && own_visible;
    registry.emplace_or_replace<InheritedVisibility>(entity, InheritedVisibility { visible });
    if (const auto* children = registry.try_get<Children>(entity); children) {
      for (const auto child : children->entities) {
        visit(child, visible);
      }
    }
  };

  const auto visit_roots = [&](auto&& view) {
    for (auto entity : view) {
      if (!has_valid_parent(registry, entity)) {
        visit(entity, true);
      }
    }
  };
  visit_roots(registry.view<const Visibility>());
  visit_roots(registry.view<const MeshRenderer>());
  visit_roots(registry.view<const PointLight>());
  visit_roots(registry.view<const SpotLight>());
  visit_roots(registry.view<const DirectionalLight>());
  visit_roots(registry.view<const Children>());

  // Cycles and orphaned subtrees do not have a root reachable from the views
  // above. Compute the parent chain directly so legacy Parent links without a
  // Children cache still inherit Hidden/Visible state.
  std::unordered_map<entt::entity, bool> inherited_cache;
  std::unordered_set<entt::entity> inherited_visiting;
  std::function<bool(entt::entity)> inherited_for = [&](entt::entity entity) -> bool {
    if (!registry.valid(entity)) {
      return true;
    }
    if (const auto found = inherited_cache.find(entity); found != inherited_cache.end()) {
      return found->second;
    }
    if (!inherited_visiting.insert(entity).second) {
      return true;
    }
    bool own_visible = true;
    if (const auto* visibility = registry.try_get<Visibility>(entity); visibility) {
      own_visible = *visibility != Visibility::Hidden;
    }
    bool parent_visible = true;
    if (
      const auto* parent = registry.try_get<Parent>(entity); parent && parent->entity != entt::null
    ) {
      parent_visible = inherited_for(parent->entity);
    }
    inherited_visiting.erase(entity);
    const bool visible = parent_visible && own_visible;
    inherited_cache.emplace(entity, visible);
    return visible;
  };
  const auto visit_fallback = [&](auto&& view) {
    for (auto entity : view) {
      if (!visited.contains(entity)) {
        bool parent_visible = true;
        if (
          const auto* parent = registry.try_get<Parent>(entity);
          parent && parent->entity != entt::null
        ) {
          parent_visible = inherited_for(parent->entity);
        }
        visit(entity, parent_visible);
      }
    }
  };
  visit_fallback(registry.view<const Visibility>());
  visit_fallback(registry.view<const MeshRenderer>());
  visit_fallback(registry.view<const PointLight>());
  visit_fallback(registry.view<const SpotLight>());
  visit_fallback(registry.view<const DirectionalLight>());
}

} // namespace hierro

namespace hierro {
std::string_view TransformPlugin::name() const {
  return "transform";
}

hierro::Status TransformPlugin::build(App& app) {
  app.world().enable_change_tracking<Transform>();
  app.world().enable_change_tracking<Parent>();
  for (auto entity : app.world().registry().view<Transform>()) {
    app.world().mark_changed<Transform>(entity);
  }
  for (auto entity : app.world().registry().view<Parent>()) {
    app.world().mark_changed<Parent>(entity);
  }
  app
    .add_system(
      Stage::TransformPropagate,
      [](World& world) -> hierro::Status {
        update_world_transforms_incremental(world);
        update_visibility(world.registry());
        update_billboards(world.registry());
        return hierro::Ok();
      }
    )
    .in_set<TransformPlugin>();
  app.add_system(Stage::Last, [](World& world) -> hierro::Status {
    if (auto* tracker = world.try_change_tracker<Transform>(); tracker) {
      tracker->clear();
    }
    if (auto* tracker = world.try_change_tracker<Parent>(); tracker) {
      tracker->clear();
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
