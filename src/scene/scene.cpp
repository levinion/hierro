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

void Scene::update_transforms() {
  std::unordered_set<entt::entity> visiting;
  std::unordered_set<entt::entity> visited;

  std::function<glm::mat4(entt::entity)> update = [&](entt::entity entity) -> glm::mat4 {
    if (!this->registry_.valid(entity)) {
      return glm::mat4(1.f);
    }
    if (visited.contains(entity)) {
      return this->registry_.get<WorldTransform>(entity).matrix;
    }
    if (!this->registry_.all_of<Transform, WorldTransform>(entity)) {
      return glm::mat4(1.f);
    }
    if (visiting.contains(entity)) {
      return glm::mat4(1.f);
    }

    visiting.insert(entity);
    const glm::mat4 local = this->registry_.get<Transform>(entity).matrix();
    glm::mat4 world = local;
    if (const auto* parent = this->registry_.try_get<Parent>(entity)) {
      const auto parent_entity = parent->entity;
      if (
        parent_entity != entt::null && this->registry_.valid(parent_entity)
        && this->registry_.all_of<Transform, WorldTransform>(parent_entity)
        && !visiting.contains(parent_entity)
      ) {
        world = update(parent_entity) * local;
      }
    }
    visiting.erase(entity);
    visited.insert(entity);
    this->registry_.get<WorldTransform>(entity).matrix = world;
    return world;
  };

  for (auto entity : this->registry_.view<Transform, WorldTransform>()) {
    update(entity);
  }
}

} // namespace hierro
