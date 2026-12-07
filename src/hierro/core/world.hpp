#pragma once

#include <entt/entt.hpp>
#include "hierro/core/status.hpp"
#include "hierro/core/change_tracking.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/hierarchy.hpp"
#include <algorithm>
#include <functional>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <memory>
#include <type_traits>
#include <utility>

namespace hierro {

// Thin ECS facade plus type-erased global resources in registry ctx().
class World {
public:
  World() = default;

  ~World() {
    for (auto* tracker : this->change_trackers_) {
      tracker->disconnect();
    }
    this->change_trackers_.clear();
  }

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

  void set_parent(entt::entity child, entt::entity parent) {
    hierro::set_parent(this->registry_, child, parent);
  }

  void despawn_recursive(entt::entity entity) {
    hierro::despawn_recursive(this->registry_, entity);
  }

  template<typename T>
  ChangeTracker<T>& enable_change_tracking() {
    using TrackerPtr = std::unique_ptr<ChangeTracker<T>>;
    if (auto* existing = this->try_resource<TrackerPtr>(); existing && *existing) {
      return **existing;
    }
    auto tracker = std::make_unique<ChangeTracker<T>>(this->registry_);
    tracker->on_dispose = [this](ChangeTrackerBase* value) {
      std::erase(this->change_trackers_, value);
    };
    if (auto* existing = this->try_resource<TrackerPtr>(); existing) {
      *existing = std::move(tracker);
      this->change_trackers_.push_back(existing->get());
      return **existing;
    }
    auto& inserted = *this->insert_resource<TrackerPtr>(std::move(tracker));
    this->change_trackers_.push_back(&inserted);
    return inserted;
  }

  template<typename T>
  ChangeTracker<T>* try_change_tracker() {
    auto* tracker = this->try_resource<std::unique_ptr<ChangeTracker<T>>>();
    return tracker && *tracker ? tracker->get() : nullptr;
  }

  template<typename T>
  const ChangeTracker<T>* try_change_tracker() const {
    const auto* tracker = this->try_resource<std::unique_ptr<ChangeTracker<T>>>();
    return tracker && *tracker ? tracker->get() : nullptr;
  }

  template<typename T>
  void mark_changed(entt::entity entity) {
    if (this->registry_.valid(entity) && this->registry_.all_of<T>(entity)) {
      this->registry_.patch<T>(entity, [](T&) {});
    }
  }

  // Mutable component access that participates in change tracking. Prefer
  // these helpers over registry.get<T>() so downstream derived state (for
  // example TransformPropagate) sees the write in the same frame.
  template<typename T>
  T& get_mut(entt::entity entity) {
    T& component = this->registry_.get<T>(entity);
    this->mark_changed<T>(entity);
    return component;
  }

  template<typename T>
  T* try_get_mut(entt::entity entity) {
    T* component = this->registry_.try_get<T>(entity);
    if (component) {
      this->mark_changed<T>(entity);
    }
    return component;
  }

  template<typename T, typename Fn>
  bool modify(entt::entity entity, Fn&& fn) {
    T* component = this->registry_.try_get<T>(entity);
    if (!component) {
      return false;
    }
    std::invoke(std::forward<Fn>(fn), *component);
    this->mark_changed<T>(entity);
    return true;
  }

  template<typename T, typename Fn>
  void read_events(EventCursor<T>& cursor, Fn&& fn) const {
    if (const auto* events = this->try_resource<Events<T>>()) {
      events->read(cursor, std::forward<Fn>(fn));
    }
  }

  template<typename T>
  void send_event(T event) {
    this->ensure_resource<Events<T>>().send(std::move(event));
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
  std::vector<ChangeTrackerBase*> change_trackers_;
  entt::registry registry_;
};

} // namespace hierro
