#include "hierro/core/spatial/transform_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/spatial/transform.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace hierro {
namespace {

struct TransformChangeState {
  ChangeCursor transform_cursor;
  ChangeCursor parent_cursor;
};

bool has_valid_parent(const entt::registry& registry, entt::entity entity) {
  const auto* parent = registry.try_get<Parent>(entity);
  return parent && parent->entity != entt::null && registry.valid(parent->entity);
}

// Computes world matrices from the local Transform and Parent chain. One
// propagator is shared across a propagation pass so each entity is evaluated
// at most once; visiting guards malformed parent cycles.
class TransformPropagator {
public:
  explicit TransformPropagator(entt::registry& registry) : registry_(registry) {}

  glm::mat4 update(entt::entity entity) {
    if (!this->registry_.valid(entity)) {
      return glm::mat4(1.f);
    }
    if (this->visited_.contains(entity)) {
      return this->registry_.get<GlobalTransform>(entity).matrix;
    }
    if (!this->registry_.all_of<Transform, GlobalTransform>(entity)) {
      return glm::mat4(1.f);
    }
    if (this->visiting_.contains(entity)) {
      return glm::mat4(1.f);
    }

    this->visiting_.insert(entity);
    const glm::mat4 local = this->registry_.get<Transform>(entity).matrix();
    glm::mat4 world = local;
    if (const auto* parent = this->registry_.try_get<Parent>(entity)) {
      const auto parent_entity = parent->entity;
      if (
        parent_entity != entt::null && this->registry_.valid(parent_entity)
        && this->registry_.all_of<Transform, GlobalTransform>(parent_entity)
        && !this->visiting_.contains(parent_entity)
      ) {
        world = this->update(parent_entity) * local;
      }
    }
    this->visiting_.erase(entity);
    this->visited_.insert(entity);
    this->registry_.get<GlobalTransform>(entity).matrix = world;
    return world;
  }

private:
  entt::registry& registry_;
  std::unordered_set<entt::entity> visited_;
  std::unordered_set<entt::entity> visiting_;
};

void update_visibility_subtree(
  entt::registry& registry,
  entt::entity entity,
  bool parent_visible,
  std::unordered_set<entt::entity>& visited
) {
  if (!registry.valid(entity) || !visited.insert(entity).second) {
    return;
  }
  bool own_visible = true;
  if (const auto* visibility = registry.try_get<Visibility>(entity)) {
    own_visible = *visibility != Visibility::Hidden;
  }
  const bool visible = parent_visible && own_visible;
  registry.emplace_or_replace<InheritedVisibility>(entity, InheritedVisibility { visible });
  if (const auto* children = registry.try_get<Children>(entity)) {
    for (const auto child : children->entities) {
      update_visibility_subtree(registry, child, visible, visited);
    }
  }
}

bool inherited_visibility(
  const entt::registry& registry,
  entt::entity entity,
  std::unordered_map<entt::entity, bool>& cache,
  std::unordered_set<entt::entity>& visiting
) {
  if (!registry.valid(entity)) {
    return true;
  }
  if (const auto found = cache.find(entity); found != cache.end()) {
    return found->second;
  }
  if (!visiting.insert(entity).second) {
    return true;
  }
  bool own_visible = true;
  if (const auto* visibility = registry.try_get<Visibility>(entity)) {
    own_visible = *visibility != Visibility::Hidden;
  }
  bool parent_visible = true;
  if (
    const auto* parent = registry.try_get<Parent>(entity);
    parent && parent->entity != entt::null
  ) {
    parent_visible = inherited_visibility(registry, parent->entity, cache, visiting);
  }
  visiting.erase(entity);
  const bool visible = parent_visible && own_visible;
  cache.emplace(entity, visible);
  return visible;
}

} // namespace

void update_world_transforms(entt::registry& registry) {
  for (auto entity : registry.view<Transform>(entt::exclude<GlobalTransform>)) {
    registry.emplace<GlobalTransform>(entity);
  }

  TransformPropagator propagator(registry);
  for (auto entity : registry.view<Transform, GlobalTransform>()) {
    propagator.update(entity);
  }
}

void update_world_transforms_incremental(World& world) {
  auto& registry = world.registry();
  auto& change_state = world.ensure_resource<TransformChangeState>();

  auto* transform_changes = world.try_change_tracker<Transform>();
  auto* parent_changes = world.try_change_tracker<Parent>();
  if (!transform_changes || !parent_changes) {
    update_world_transforms(registry);
    return;
  }

  auto& transform_cursor = change_state.transform_cursor;
  auto& parent_cursor = change_state.parent_cursor;
  if (
    !transform_changes->any_since(transform_cursor)
    && !parent_changes->any_since(parent_cursor)
  ) {
    return;
  }
  if (
    transform_changes->any_removed_since(transform_cursor)
    || parent_changes->any_removed_since(parent_cursor)
  ) {
    update_world_transforms(registry);
    transform_changes->advance(transform_cursor);
    parent_changes->advance(parent_cursor);
    return;
  }

  std::vector<entt::entity> dirty;
  std::unordered_set<entt::entity> dirty_set;
  const auto mark_dirty = [&](entt::entity entity) {
    if (dirty_set.insert(entity).second) {
      dirty.push_back(entity);
    }
  };
  transform_changes->for_each_added(transform_cursor, mark_dirty);
  transform_changes->for_each_changed(transform_cursor, mark_dirty);
  parent_changes->for_each_added(parent_cursor, mark_dirty);
  parent_changes->for_each_changed(parent_cursor, mark_dirty);

  std::vector<entt::entity> closure;
  std::unordered_set<entt::entity> seen;
  std::vector<entt::entity> stack = dirty;
  while (!stack.empty()) {
    const auto entity = stack.back();
    stack.pop_back();
    if (!registry.valid(entity) || !seen.insert(entity).second) {
      continue;
    }
    closure.push_back(entity);
    if (const auto* children = registry.try_get<Children>(entity); children) {
      for (const auto child : children->entities) {
        stack.push_back(child);
      }
    }
  }

  for (const auto entity : closure) {
    if (
      registry.valid(entity) && registry.all_of<Transform>(entity)
      && !registry.all_of<GlobalTransform>(entity)
    ) {
      registry.emplace<GlobalTransform>(entity);
    }
  }

  TransformPropagator propagator(registry);
  for (const auto entity : closure) {
    if (!registry.valid(entity)) {
      continue;
    }
    propagator.update(entity);
  }

  transform_changes->advance(transform_cursor);
  parent_changes->advance(parent_cursor);
}

void update_visibility(entt::registry& registry) {
  std::unordered_set<entt::entity> visited;
  const auto& entities = registry.storage<entt::entity>();

  for (const auto entity : entities) {
    if (registry.valid(entity) && !has_valid_parent(registry, entity)) {
      update_visibility_subtree(registry, entity, true, visited);
    }
  }

  // Cycles and orphaned subtrees do not have a root reachable from the views
  // above. Compute the parent chain directly so legacy Parent links without a
  // Children cache still inherit Hidden/Visible state.
  std::unordered_map<entt::entity, bool> inherited_cache;
  std::unordered_set<entt::entity> inherited_visiting;
  for (const auto entity : entities) {
    if (!registry.valid(entity) || visited.contains(entity)) {
      continue;
    }
    bool parent_visible = true;
    if (
      const auto* parent = registry.try_get<Parent>(entity);
      parent && parent->entity != entt::null
    ) {
      parent_visible = inherited_visibility(
        registry,
        parent->entity,
        inherited_cache,
        inherited_visiting
      );
    }
    update_visibility_subtree(registry, entity, parent_visible, visited);
  }
}

} // namespace hierro

namespace hierro {
std::string_view TransformPlugin::name() const {
  return "transform";
}

hierro::Status TransformPlugin::build(App& app) {
  auto& types = app.world().ensure_resource<TypeRegistry>();
  types.register_component<Transform>("Transform");
  types.register_component<Visibility>("Visibility");
  app.world().register_required<Transform, GlobalTransform>();
  app.world().register_required<Visibility, InheritedVisibility>();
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
        return hierro::Ok();
      }
    )
    .in_set<TransformPropagateSet>();
  return hierro::Ok();
}

} // namespace hierro
