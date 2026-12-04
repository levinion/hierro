#pragma once

#include <entt/entt.hpp>
#include "hierro/core/status.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace hierro {

// Thin ECS facade plus type-erased global resources in registry ctx().
class World {
public:
  World() = default;
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  entt::registry& registry() {
    return this->registry_;
  }

  const entt::registry& registry() const {
    return this->registry_;
  }

  entt::entity spawn() {
    return this->registry_.create();
  }

  template<typename... Components>
  entt::entity spawn(Components&&... components) {
    const entt::entity entity = this->registry_.create();
    (this->registry_
       .emplace<std::decay_t<Components>>(entity, std::forward<Components>(components)),
     ...);
    return entity;
  }

  void despawn(entt::entity entity) {
    if (this->registry_.valid(entity)) {
      this->registry_.destroy(entity);
    }
  }

  template<typename T, typename... Args>
  T& insert_resource(Args&&... args) {
    return this->registry_.ctx().insert_or_assign<T>(T(std::forward<Args>(args)...));
  }

  template<typename T, typename... Args>
  T& ensure_resource(Args&&... args) {
    if (auto* existing = this->registry_.ctx().find<T>()) {
      return *existing;
    }
    return this->registry_.ctx().emplace<T>(std::forward<Args>(args)...);
  }

  template<typename T>
  bool has_resource() const {
    return this->registry_.ctx().contains<T>();
  }

  template<typename T>
  T* try_resource() {
    return this->registry_.ctx().find<T>();
  }

  template<typename T>
  const T* try_resource() const {
    return this->registry_.ctx().find<T>();
  }

  template<typename T>
  hierro::StatusOr<T*>
  require_resource(std::string_view missing_msg = "required resource is not registered") {
    if (auto* value = this->try_resource<T>()) {
      return value;
    }
    return hierro::FailedPrecondition(std::string(missing_msg));
  }

  template<typename... Components, typename Fn>
  void each(Fn&& fn) {
    this->registry_.view<Components...>().each(std::forward<Fn>(fn));
  }

  template<typename T>
  T& resource() {
    if (auto* value = this->registry_.ctx().find<T>()) {
      return *value;
    }
    std::fprintf(stderr, "error: requested resource is not registered\n");
    std::abort();
  }

  template<typename T>
  const T& resource() const {
    if (const auto* value = this->registry_.ctx().find<T>()) {
      return *value;
    }
    std::fprintf(stderr, "error: requested resource is not registered\n");
    std::abort();
  }

  template<typename T>
  void remove_resource() {
    this->registry_.ctx().erase<T>();
  }

private:
  entt::registry registry_;
};

} // namespace hierro
