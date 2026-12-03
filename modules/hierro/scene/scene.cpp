#include "hierro/scene/scene.hpp"
#include <functional>
#include <unordered_set>

namespace hierro {

entt::entity Scene::create_entity(std::string_view name) {
  const entt::entity entity = this->registry_.create();
  this->registry_.emplace<Transform>(entity);
  this->registry_.emplace<WorldTransform>(entity);
  if (!name.empty()) {
    this->registry_.emplace<Name>(entity, std::string(name));
  }
  return entity;
}

void Scene::destroy_entity(entt::entity entity) {
  if (this->registry_.valid(entity)) {
    this->registry_.destroy(entity);
  }
}

entt::registry& Scene::registry() {
  return this->registry_;
}

const entt::registry& Scene::registry() const {
  return this->registry_;
}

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

void Scene::update_transforms() {
  update_world_transforms(this->registry_);
}

} // namespace hierro
