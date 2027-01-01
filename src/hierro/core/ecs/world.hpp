#pragma once

#include <entt/entt.hpp>
#include "hierro/core/base/status.hpp"
#include "hierro/core/ecs/change_tracking.hpp"
#include "hierro/core/ecs/events.hpp"
#include "hierro/core/spatial/hierarchy.hpp"
#include "hierro/core/base/log.hpp"
#include <algorithm>
#include <functional>
#include <source_location>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <memory>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hierro {

class World;
class EntityMut;
class EntityRef;
class ChildBuilder;

template<typename Component, typename Required>
struct RequiredComponentRegistration {};

template<typename Component, typename Required>
void register_required_on_construct(entt::registry& registry, entt::entity entity) {
  if (!registry.all_of<Required>(entity)) {
    registry.emplace<Required>(entity);
  }
}

template<typename E>
struct Trigger {
  entt::entity target = entt::null;
  entt::entity current = entt::null;
  const E& event;

  Trigger(entt::entity target_, entt::entity current_, const E& event_) :
    target(target_),
    current(current_),
    event(event_) {}

  bool propagation_stopped() const noexcept {
    return this->stopped_;
  }

  void stop_propagation() noexcept {
    this->stopped_ = true;
  }

private:
  bool stopped_ = false;
};

template<typename E>
struct ObserverList {
  using Callback = std::function<void(World&, Trigger<E>&)>;
  std::vector<Callback> callbacks;
  std::vector<Callback> pending_add;
  uint32_t dispatch_depth = 0;
};

// Type-erased hook so World::despawn can clear entity-bound observers without
// knowing the event types involved.
struct EntityObserverCleanup {
  virtual ~EntityObserverCleanup() = default;
  virtual void clear_entity(entt::entity entity) = 0;
};

template<typename E>
struct EntityObserverList final: EntityObserverCleanup {
  using Callback = std::function<void(World&, Trigger<E>&)>;

  struct PendingAdd {
    entt::entity entity = entt::null;
    Callback callback;
  };

  std::unordered_map<entt::entity, std::vector<Callback>> callbacks;
  std::vector<PendingAdd> pending_add;
  uint32_t dispatch_depth = 0;

  void clear_entity(entt::entity entity) override {
    this->callbacks.erase(entity);
    std::erase_if(this->pending_add, [entity](const PendingAdd& entry) {
      return entry.entity == entity;
    });
  }
};

// Thin ECS facade plus type-erased global resources in registry ctx().
class World {
public:
  World() = default;

  ~World() {
    for (auto* tracker : this->change_trackers_) {
      tracker->disconnect();
    }
    this->change_trackers_.clear();
    this->entity_observer_cleanups_.clear();
  }

  World(const World&) = delete;
  World& operator=(const World&) = delete;

  entt::registry& registry() {
    return this->registry_;
  }

  const entt::registry& registry() const {
    return this->registry_;
  }

  EntityMut entity(entt::entity entity);
  EntityRef entity(entt::entity entity) const;
  EntityMut spawn_empty();

  entt::entity spawn() {
    return this->registry_.create();
  }

  template<typename... Components>
  entt::entity spawn(Components&&... components) {
    const entt::entity entity = this->registry_.create();
    (this->registry_
       .emplace_or_replace<std::decay_t<Components>>(entity, std::forward<Components>(components)),
     ...);
    return entity;
  }

  void despawn(entt::entity entity) {
    if (this->registry_.valid(entity)) {
      this->clear_entity_observers(entity);
      this->registry_.destroy(entity);
    }
  }

  bool valid(entt::entity entity) const {
    return this->registry_.valid(entity);
  }

  template<typename... Components>
  bool has(entt::entity entity) const {
    return this->valid(entity) && this->registry_.all_of<Components...>(entity);
  }

  template<typename... Components>
  bool any_of(entt::entity entity) const {
    return this->valid(entity) && this->registry_.any_of<Components...>(entity);
  }

  // Read-only access. Mutable writes go through get_mut/try_get_mut/modify so
  // they participate in change tracking.
  template<typename T>
  const T& get(entt::entity entity) const {
    return this->registry_.get<T>(entity);
  }

  template<typename T>
  const T* try_get(entt::entity entity) const {
    return this->valid(entity) ? this->registry_.try_get<T>(entity) : nullptr;
  }

  template<typename T, typename... Args>
    requires(!std::is_empty_v<T>)
  T& emplace(entt::entity entity, Args&&... args) {
    return this->registry_.emplace<T>(entity, std::forward<Args>(args)...);
  }

  template<typename T, typename... Args>
    requires std::is_empty_v<T>
  void emplace(entt::entity entity, Args&&... args) {
    this->registry_.emplace<T>(entity, std::forward<Args>(args)...);
  }

  template<typename T, typename... Args>
    requires(!std::is_empty_v<T>)
  T& emplace_or_replace(entt::entity entity, Args&&... args) {
    return this->registry_.emplace_or_replace<T>(entity, std::forward<Args>(args)...);
  }

  template<typename T, typename... Args>
    requires std::is_empty_v<T>
  void emplace_or_replace(entt::entity entity, Args&&... args) {
    this->registry_.emplace_or_replace<T>(entity, std::forward<Args>(args)...);
  }

  template<typename... Components>
  void remove(entt::entity entity) {
    if (this->valid(entity)) {
      (this->registry_.remove<Components>(entity), ...);
    }
  }

  template<typename... Components>
  auto view() {
    return this->registry_.view<Components...>();
  }

  template<typename... Components>
  auto view() const {
    return this->registry_.view<Components...>();
  }

  void set_parent(entt::entity child, entt::entity parent) {
    hierro::set_parent(this->registry_, child, parent);
  }

  void despawn_recursive(entt::entity entity) {
    if (!this->valid(entity)) {
      return;
    }
    for (const auto descendant : hierro::collect_subtree(this->registry_, entity)) {
      this->clear_entity_observers(descendant);
    }
    hierro::despawn_recursive(this->registry_, entity);
  }

  // Ensures Required is present whenever Component is constructed, including
  // entities created before registration. Registering the same pair twice is a
  // no-op.
  template<typename Component, typename Required>
  void register_required() {
    if (this->registry_.ctx().contains<RequiredComponentRegistration<Component, Required>>()) {
      return;
    }
    this->registry_.on_construct<Component>()
      .template connect<&register_required_on_construct<Component, Required>>();
    this->registry_.ctx().emplace<RequiredComponentRegistration<Component, Required>>();
    for (auto entity : this->registry_.view<Component>()) {
      if (!this->registry_.all_of<Required>(entity)) {
        this->registry_.emplace<Required>(entity);
      }
    }
  }

  template<typename E, typename Fn>
  void observe(Fn&& fn) {
    using FnType = std::decay_t<Fn>;
    static_assert(
      std::is_invocable_v<FnType&, World&, Trigger<E>&>
        || std::is_invocable_v<FnType&, World&, const E&>
        || std::is_invocable_v<FnType&, World&, entt::entity, const E&>,
      "observer must be callable as (World&, Trigger<E>&), (World&, const E&) or "
      "(World&, entt::entity, const E&)"
    );
    auto& observers = this->ensure_resource<ObserverList<E>>();
    auto callback = typename ObserverList<E>::Callback(
      [fn = std::forward<Fn>(fn)](World& world, Trigger<E>& ctx) mutable {
        if constexpr (std::is_invocable_v<FnType&, World&, Trigger<E>&>) {
          std::invoke(fn, world, ctx);
        } else if constexpr (std::is_invocable_v<FnType&, World&, entt::entity, const E&>) {
          std::invoke(fn, world, ctx.target, ctx.event);
        } else {
          std::invoke(fn, world, ctx.event);
        }
      }
    );
    if (observers.dispatch_depth > 0) {
      observers.pending_add.push_back(std::move(callback));
    } else {
      observers.callbacks.push_back(std::move(callback));
    }
  }

  template<typename E, typename Fn>
  void observe_entity(entt::entity entity, Fn&& fn) {
    if (!this->valid(entity)) {
      return;
    }
    using FnType = std::decay_t<Fn>;
    static_assert(
      std::is_invocable_v<FnType&, World&, Trigger<E>&>
        || std::is_invocable_v<FnType&, World&, const E&>,
      "entity observer must be callable as (World&, Trigger<E>&) or (World&, const E&)"
    );
    auto& observers = this->ensure_resource<EntityObserverList<E>>();
    this->register_entity_observer_cleanup(&observers);
    auto callback = typename EntityObserverList<E>::Callback(
      [fn = std::forward<Fn>(fn)](World& world, Trigger<E>& ctx) mutable {
        if constexpr (std::is_invocable_v<FnType&, World&, Trigger<E>&>) {
          std::invoke(fn, world, ctx);
        } else {
          std::invoke(fn, world, ctx.event);
        }
      }
    );
    if (observers.dispatch_depth > 0) {
      observers.pending_add.push_back(
        typename EntityObserverList<E>::PendingAdd { entity, std::move(callback) }
      );
    } else {
      observers.callbacks[entity].push_back(std::move(callback));
    }
  }

  template<typename E>
  void trigger(const E& event) {
    this->trigger(entt::null, event);
  }

  template<typename E>
  void trigger(entt::entity target, const E& event) {
    Trigger<E> ctx { target, target, event };
    if (this->valid(target)) {
      auto* observers = this->try_resource<EntityObserverList<E>>();
      if (observers) {
        this->register_entity_observer_cleanup(observers);
        ++observers->dispatch_depth;
        const auto found = observers->callbacks.find(target);
        if (found != observers->callbacks.end()) {
          const auto callbacks = found->second;
          for (const auto& callback : callbacks) {
            if (!this->valid(target)) {
              break;
            }
            callback(*this, ctx);
          }
        }
        --observers->dispatch_depth;
        this->flush_entity_observer_pending(*observers);
      }
    }
    this->dispatch_global_observers(ctx);
  }

  template<typename E>
  void trigger_bubbling(entt::entity target, const E& event) {
    if (!this->valid(target)) {
      return;
    }
    Trigger<E> ctx { target, target, event };
    auto* observers = this->try_resource<EntityObserverList<E>>();
    if (observers) {
      this->register_entity_observer_cleanup(observers);
      ++observers->dispatch_depth;
    }
    std::unordered_set<entt::entity> visited;
    entt::entity node = target;
    while (node != entt::null && this->valid(node) && visited.insert(node).second) {
      ctx.current = node;
      if (observers) {
        const auto found = observers->callbacks.find(node);
        if (found != observers->callbacks.end()) {
          const auto callbacks = found->second;
          for (const auto& callback : callbacks) {
            if (!this->valid(node)) {
              break;
            }
            callback(*this, ctx);
          }
        }
      }
      if (ctx.propagation_stopped() || !this->valid(node)) {
        break;
      }
      const auto* parent = this->registry_.try_get<Parent>(node);
      node = parent ? parent->entity : entt::null;
    }
    if (observers) {
      --observers->dispatch_depth;
      this->flush_entity_observer_pending(*observers);
    }
    ctx.current = target;
    this->dispatch_global_observers(ctx);
  }

  uint64_t change_tick() const {
    return this->change_tick_;
  }

  uint64_t advance_change_tick() {
    ++this->change_tick_;
    return this->change_tick_;
  }

  void begin_frame_change_tracking() {
    this->prev_frame_tick_ = this->current_frame_tick_;
    this->current_frame_tick_ = this->change_tick_;
    for (auto* tracker : this->change_trackers_) {
      tracker->prune_removed(this->prev_frame_tick_);
    }
  }

  template<typename T>
  ChangeTracker<T>& enable_change_tracking() {
    using TrackerPtr = std::unique_ptr<ChangeTracker<T>>;
    if (auto* existing = this->try_resource<TrackerPtr>(); existing && *existing) {
      return **existing;
    }
    auto tracker = std::make_unique<ChangeTracker<T>>(this->registry_, &this->change_tick_);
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
    if constexpr (std::is_base_of_v<EntityObserverCleanup, T>) {
      if (auto* existing = this->try_resource<T>(); existing) {
        std::erase(
          this->entity_observer_cleanups_,
          static_cast<EntityObserverCleanup*>(existing)
        );
      }
    }
    auto& inserted =
      this->registry_.ctx().insert_or_assign<T>(T(std::forward<Args>(args)...));
    if constexpr (std::is_base_of_v<EntityObserverCleanup, T>) {
      this->register_entity_observer_cleanup(&inserted);
    }
    return inserted;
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
  T& resource(std::source_location loc = std::source_location::current()) {
    if (auto* value = this->registry_.ctx().find<T>()) {
      return *value;
    }
    this->missing_resource<T>(loc);
  }

  template<typename T>
  const T& resource(std::source_location loc = std::source_location::current()) const {
    if (const auto* value = this->registry_.ctx().find<T>()) {
      return *value;
    }
    this->missing_resource<T>(loc);
  }

  template<typename T>
  void remove_resource() {
    if constexpr (std::is_base_of_v<EntityObserverCleanup, T>) {
      if (auto* existing = this->try_resource<T>(); existing) {
        std::erase(
          this->entity_observer_cleanups_,
          static_cast<EntityObserverCleanup*>(existing)
        );
      }
    }
    this->registry_.ctx().erase<T>();
  }

private:
  template<typename E>
  void dispatch_global_observers(Trigger<E>& ctx) {
    auto* observers = this->try_resource<ObserverList<E>>();
    if (!observers) {
      return;
    }
    struct DispatchScope {
      uint32_t& depth;
      explicit DispatchScope(uint32_t& value) : depth(value) {
        ++this->depth;
      }
      ~DispatchScope() {
        --this->depth;
      }
      DispatchScope(const DispatchScope&) = delete;
      DispatchScope& operator=(const DispatchScope&) = delete;
    };
    {
      DispatchScope scope(observers->dispatch_depth);
      for (size_t index = 0; index < observers->callbacks.size(); ++index) {
        observers->callbacks[index](*this, ctx);
      }
    }
    if (observers->dispatch_depth == 0 && !observers->pending_add.empty()) {
      observers->callbacks.reserve(
        observers->callbacks.size() + observers->pending_add.size()
      );
      for (auto& callback : observers->pending_add) {
        observers->callbacks.push_back(std::move(callback));
      }
      observers->pending_add.clear();
    }
  }

  template<typename E>
  void flush_entity_observer_pending(EntityObserverList<E>& observers) {
    if (observers.dispatch_depth > 0 || observers.pending_add.empty()) {
      return;
    }
    for (auto& pending : observers.pending_add) {
      if (this->valid(pending.entity)) {
        observers.callbacks[pending.entity].push_back(std::move(pending.callback));
      }
    }
    observers.pending_add.clear();
  }

  void register_entity_observer_cleanup(EntityObserverCleanup* list) {
    if (std::find(this->entity_observer_cleanups_.begin(), this->entity_observer_cleanups_.end(), list)
        == this->entity_observer_cleanups_.end()) {
      this->entity_observer_cleanups_.push_back(list);
    }
  }

  void clear_entity_observers(entt::entity entity) {
    for (auto* list : this->entity_observer_cleanups_) {
      list->clear_entity(entity);
    }
  }

  template<typename T>
  [[noreturn]] void missing_resource(const std::source_location& loc) const {
    const auto type_name = entt::type_name<T>::value();
    if (log::should_log(LogLevel::Error, "ecs")) {
      log::error(
        "ecs",
        "missing resource '{}' at {}:{} in {}",
        type_name,
        loc.file_name(),
        loc.line(),
        loc.function_name()
      );
    } else {
      std::fprintf(
        stderr,
        "error: missing resource '%s' at %s:%u in %s\n",
        std::string(type_name).c_str(),
        loc.file_name(),
        loc.line(),
        loc.function_name()
      );
    }
    std::abort();
  }

  std::vector<ChangeTrackerBase*> change_trackers_;
  std::vector<EntityObserverCleanup*> entity_observer_cleanups_;
  entt::registry registry_;
  uint64_t change_tick_ = 1;
  uint64_t current_frame_tick_ = 1;
  uint64_t prev_frame_tick_ = 0;
};

// Lightweight, non-owning entity view. It only stores a World pointer and an
// entity id, so chaining never allocates.
class EntityMut {
public:
  EntityMut() = default;

  EntityMut(World* world, entt::entity entity) : world_(world), entity_(entity) {}

  entt::entity id() const {
    return this->entity_;
  }

  bool valid() const {
    return this->world_ != nullptr && this->world_->valid(this->entity_);
  }

  explicit operator bool() const {
    return this->valid();
  }

  template<typename... Components>
  bool has() const {
    return this->valid() && this->world_->has<Components...>(this->entity_);
  }

  template<typename T>
  const T& get() const {
    return this->world_->get<T>(this->entity_);
  }

  template<typename T>
  const T* try_get() const {
    return this->valid() ? this->world_->try_get<T>(this->entity_) : nullptr;
  }

  template<typename T>
  T& get_mut() {
    return this->world_->get_mut<T>(this->entity_);
  }

  template<typename T>
  T* try_get_mut() {
    return this->valid() ? this->world_->try_get_mut<T>(this->entity_) : nullptr;
  }

  template<typename T, typename Fn>
  bool modify(Fn&& fn) {
    return this->valid()
      && this->world_->modify<T>(this->entity_, std::forward<Fn>(fn));
  }

  template<typename E>
  EntityMut& trigger(const E& event) {
    if (this->valid()) {
      this->world_->trigger(this->entity_, event);
    }
    return *this;
  }

  template<typename E>
  EntityMut& trigger_bubbling(const E& event) {
    if (this->valid()) {
      this->world_->trigger_bubbling(this->entity_, event);
    }
    return *this;
  }

  template<typename E, typename Fn>
  EntityMut& observe(Fn&& fn) {
    if (this->valid()) {
      this->world_->observe_entity<E>(this->entity_, std::forward<Fn>(fn));
    }
    return *this;
  }

  template<typename... Components>
  EntityMut& insert(Components&&... components) {
    if (!this->world_ || !this->world_->registry().valid(this->entity_)) {
      return *this;
    }
    (this->world_->registry().emplace_or_replace<std::decay_t<Components>>(
       this->entity_,
       std::forward<Components>(components)
     ),
     ...);
    (this->world_->mark_changed<std::decay_t<Components>>(this->entity_), ...);
    return *this;
  }

  template<typename... Components>
  EntityMut& remove() {
    if (!this->world_ || !this->world_->registry().valid(this->entity_)) {
      return *this;
    }
    (this->world_->registry().remove<std::decay_t<Components>>(this->entity_), ...);
    return *this;
  }

  EntityMut& add_child(entt::entity child) {
    if (this->world_) {
      this->world_->set_parent(child, this->entity_);
    }
    return *this;
  }

  template<typename Fn>
  EntityMut& with_children(Fn&& fn);

  void despawn_recursive() {
    if (this->world_) {
      this->world_->despawn_recursive(this->entity_);
    }
  }

private:
  friend class EntityRef;

  World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

// Lightweight, non-owning read-only entity view. It only stores a const World
// pointer and an entity id, so read-only code can inspect entities without
// mutable access.
class EntityRef {
public:
  EntityRef() = default;

  EntityRef(const World* world, entt::entity entity) : world_(world), entity_(entity) {}

  EntityRef(const EntityMut& entity) : world_(entity.world_), entity_(entity.entity_) {}

  entt::entity id() const {
    return this->entity_;
  }

  bool valid() const {
    return this->world_ != nullptr && this->world_->valid(this->entity_);
  }

  explicit operator bool() const {
    return this->valid();
  }

  template<typename... Components>
  bool has() const {
    return this->valid() && this->world_->has<Components...>(this->entity_);
  }

  template<typename T>
  const T& get() const {
    return this->world_->get<T>(this->entity_);
  }

  template<typename T>
  const T* try_get() const {
    return this->valid() ? this->world_->try_get<T>(this->entity_) : nullptr;
  }

private:
  const World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

// Parent handle passed to EntityMut::with_children. Spawned children are
// attached to the parent hierarchy immediately.
class ChildBuilder {
public:
  ChildBuilder() = default;

  ChildBuilder(World* world, entt::entity parent) : world_(world), parent_(parent) {}

  entt::entity id() const {
    return this->parent_;
  }

  EntityMut spawn_empty() {
    if (!this->world_) {
      return {};
    }
    const entt::entity child = this->world_->spawn();
    this->world_->set_parent(child, this->parent_);
    return EntityMut(this->world_, child);
  }

  EntityMut spawn() {
    return this->spawn_empty();
  }

  template<typename... Components>
  EntityMut spawn(Components&&... components) {
    if (!this->world_) {
      return {};
    }
    const entt::entity child = this->world_->spawn(std::forward<Components>(components)...);
    this->world_->set_parent(child, this->parent_);
    return EntityMut(this->world_, child);
  }

private:
  World* world_ = nullptr;
  entt::entity parent_ = entt::null;
};

inline EntityMut World::entity(entt::entity entity) {
  return EntityMut(this, entity);
}

inline EntityRef World::entity(entt::entity entity) const {
  return EntityRef(this, entity);
}

inline EntityMut World::spawn_empty() {
  return EntityMut(this, this->spawn());
}

template<typename Fn>
EntityMut& EntityMut::with_children(Fn&& fn) {
  if (this->world_) {
    ChildBuilder parent(this->world_, this->entity_);
    std::invoke(std::forward<Fn>(fn), parent);
  }
  return *this;
}

// Crosses script/IPC boundaries as a plain integer. The full integral
// representation (including EnTT's version bits) is preserved, so entt::null
// round-trips unchanged.
inline uint64_t entity_to_id(entt::entity entity) {
  return static_cast<uint64_t>(entt::to_integral(entity));
}

inline entt::entity entity_from_id(uint64_t id) {
  return static_cast<entt::entity>(id);
}

} // namespace hierro
