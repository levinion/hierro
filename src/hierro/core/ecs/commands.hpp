#pragma once

#include "hierro/core/base/function.hpp"
#include "hierro/core/ecs/world.hpp"
#include <entt/entt.hpp>
#include <cstddef>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace hierro {

class EntityCommands;
class ChildCommands;

// Per-system deferred structural changes. Commands never touch component
// pools while systems are running; Schedule flushes them at synchronization
// points. Entities spawned with a bound World receive their real id immediately.
class Commands {
public:
  using CommandFn = MoveOnlyFunction<void(World&)>;

  Commands() = default;

  explicit Commands(World* world) : world_(world) {}

  Commands(const Commands&) = delete;
  Commands& operator=(const Commands&) = delete;
  Commands(Commands&&) noexcept = default;
  Commands& operator=(Commands&&) noexcept = default;

  EntityCommands spawn_empty();

  template<typename... Components>
  EntityCommands spawn(Components&&... components);

  EntityCommands entity(entt::entity entity);

  void despawn(entt::entity entity) {
    this->push([entity](World& world) { world.despawn(entity); });
  }

  void set_parent(entt::entity child, entt::entity parent) {
    this->push([child, parent](World& world) { world.set_parent(child, parent); });
  }

  void despawn_recursive(entt::entity entity) {
    this->push([entity](World& world) { world.despawn_recursive(entity); });
  }

  template<typename T, typename... Args>
  void emplace(entt::entity entity, Args&&... args) {
    this->push_component<false, T>(entity, std::forward<Args>(args)...);
  }

  template<typename T, typename... Args>
  void emplace_or_replace(entt::entity entity, Args&&... args) {
    this->push_component<true, T>(entity, std::forward<Args>(args)...);
  }

  template<typename... Components>
  void insert(entt::entity entity, Components&&... components) {
    if constexpr (sizeof...(Components) == 0) {
      (void)entity;
      return;
    }
    auto values = std::make_tuple(std::forward<Components>(components)...);
    this->push([entity, values = std::move(values)](World& world) mutable {
      if (!world.valid(entity)) {
        return;
      }
      std::apply(
        [&world, entity](auto&&... unpacked) {
          (apply_component<true>(world, entity, std::forward<decltype(unpacked)>(unpacked)), ...);
        },
        values
      );
    });
  }

  template<typename T>
  void remove(entt::entity entity) {
    this->push([entity](World& world) {
      if (world.valid(entity)) {
        world.registry().remove<T>(entity);
      }
    });
  }

  template<typename T>
  void remove_resource() {
    this->push([](World& world) { world.remove_resource<T>(); });
  }

  template<typename E, typename Fn>
  void observe_entity(entt::entity entity, Fn&& fn) {
    this->push([entity, fn = std::forward<Fn>(fn)](World& world) mutable {
      world.observe_entity<E>(entity, std::move(fn));
    });
  }

  template<typename E>
  void trigger(E event) {
    this->push([event = std::move(event)](World& world) mutable { world.trigger(event); });
  }

  template<typename E>
  void trigger(entt::entity target, E event) {
    this->push([target, event = std::move(event)](World& world) mutable {
      if (target == entt::null || world.valid(target)) {
        world.trigger(target, event);
      }
    });
  }

  template<typename E>
  void trigger_bubbling(entt::entity target, E event) {
    this->push([target, event = std::move(event)](World& world) mutable {
      if (target == entt::null || world.valid(target)) {
        world.trigger_bubbling(target, event);
      }
    });
  }

  template<typename E>
  void send_event(E event) {
    this->push([event = std::move(event)](World& world) mutable {
      world.send_event(std::move(event));
    });
  }

  template<typename T, typename... Args>
  void insert_resource(Args&&... args) {
    auto values = std::make_tuple(std::forward<Args>(args)...);
    this->push([values = std::move(values)](World& world) mutable {
      std::apply(
        [&world](auto&&... unpacked) {
          world.insert_resource<T>(std::forward<decltype(unpacked)>(unpacked)...);
        },
        values
      );
    });
  }

  template<typename Fn>
  void push(Fn&& fn) {
    this->commands_.emplace_back(std::forward<Fn>(fn));
  }

  bool empty() const {
    return this->commands_.empty();
  }

  void flush(World& world) {
    if (this->commands_.empty()) {
      return;
    }
    auto commands = std::move(this->commands_);
    this->commands_.clear();
    for (auto& command : commands) {
      command(world);
    }
    // A command may enqueue another command through a captured Commands
    // object in user code. Drain those additions too.
    while (!this->commands_.empty()) {
      auto follow_up = std::move(this->commands_);
      this->commands_.clear();
      for (auto& command : follow_up) {
        command(world);
      }
    }
  }

  void append(Commands&& other) {
    for (auto& command : other.commands_) {
      this->commands_.push_back(std::move(command));
    }
    other.commands_.clear();
  }

  void bind(World& world) {
    this->world_ = &world;
  }

private:
  friend class EntityCommands;
  friend class ChildCommands;

  template<bool Replace, typename Component>
  static void apply_component(World& world, entt::entity entity, Component&& component) {
    using T = std::decay_t<Component>;
    if constexpr (Replace) {
      world.emplace_or_replace<T>(entity, std::forward<Component>(component));
    } else {
      world.emplace<T>(entity, std::forward<Component>(component));
    }
    if constexpr (!std::is_empty_v<T>) {
      world.mark_changed<T>(entity);
    }
  }

  template<bool Replace, typename T, typename... Args>
  void push_component(entt::entity entity, Args&&... args) {
    auto values = std::make_tuple(std::forward<Args>(args)...);
    this->push([entity, values = std::move(values)](World& world) mutable {
      if (!world.valid(entity)) {
        return;
      }
      std::apply(
        [&world, entity](auto&&... unpacked) {
          if constexpr (Replace) {
            world.emplace_or_replace<T>(entity, std::forward<decltype(unpacked)>(unpacked)...);
          } else {
            world.emplace<T>(entity, std::forward<decltype(unpacked)>(unpacked)...);
          }
          if constexpr (!std::is_empty_v<T>) {
            world.mark_changed<T>(entity);
          }
        },
        values
      );
    });
  }

  World* world_ = nullptr;
  std::vector<CommandFn> commands_;
};

class EntityCommands {
public:
  EntityCommands() = default;

  EntityCommands(Commands* commands, entt::entity entity) :
    commands_(commands),
    entity_(entity) {}

  entt::entity id() const {
    return this->entity_;
  }

  bool valid() const {
    return this->commands_ && this->commands_->world_
      && this->commands_->world_->valid(this->entity_);
  }

  explicit operator bool() const {
    return this->valid();
  }

  template<typename... Components>
  EntityCommands& insert(Components&&... components) {
    if (this->commands_) {
      this->commands_->insert(this->entity_, std::forward<Components>(components)...);
    }
    return *this;
  }

  template<typename... Components>
  EntityCommands& remove() {
    if (this->commands_) {
      (this->commands_->remove<Components>(this->entity_), ...);
    }
    return *this;
  }

  EntityCommands& add_child(entt::entity child) {
    if (this->commands_) {
      this->commands_->set_parent(child, this->entity_);
    }
    return *this;
  }

  template<typename Fn>
  EntityCommands& with_children(Fn&& fn);

  template<typename E, typename Fn>
  EntityCommands& observe(Fn&& fn) {
    if (this->commands_) {
      this->commands_->observe_entity<E>(this->entity_, std::forward<Fn>(fn));
    }
    return *this;
  }

  template<typename E>
  EntityCommands& trigger(E event) {
    if (this->commands_) {
      this->commands_->trigger(this->entity_, std::move(event));
    }
    return *this;
  }

  template<typename E>
  EntityCommands& trigger_bubbling(E event) {
    if (this->commands_) {
      this->commands_->trigger_bubbling(this->entity_, std::move(event));
    }
    return *this;
  }

  void despawn() {
    if (this->commands_) {
      this->commands_->despawn(this->entity_);
    }
  }

  void despawn_recursive() {
    if (this->commands_) {
      this->commands_->despawn_recursive(this->entity_);
    }
  }

private:
  Commands* commands_ = nullptr;
  entt::entity entity_ = entt::null;
};

class ChildCommands {
public:
  ChildCommands() = default;

  ChildCommands(Commands* commands, entt::entity parent) :
    commands_(commands),
    parent_(parent) {}

  EntityCommands spawn_empty() {
    return this->spawn();
  }

  template<typename... Components>
  EntityCommands spawn(Components&&... components) {
    if (!this->commands_) {
      return {};
    }
    if (this->commands_->world_) {
      auto child = this->commands_->spawn(std::forward<Components>(components)...);
      this->commands_->set_parent(child.id(), this->parent_);
      return child;
    }
    const auto parent = this->parent_;
    auto values = std::make_tuple(std::forward<Components>(components)...);
    this->commands_->push([parent, values = std::move(values)](World& world) mutable {
      std::apply(
        [&world, parent](auto&&... unpacked) {
          const auto child = world.spawn(std::forward<decltype(unpacked)>(unpacked)...);
          world.set_parent(child, parent);
        },
        values
      );
    });
    return EntityCommands(this->commands_, entt::null);
  }

private:
  Commands* commands_ = nullptr;
  entt::entity parent_ = entt::null;
};

template<typename Fn>
EntityCommands& EntityCommands::with_children(Fn&& fn) {
  if (this->commands_) {
    ChildCommands children(this->commands_, this->entity_);
    std::invoke(std::forward<Fn>(fn), children);
  }
  return *this;
}

inline EntityCommands Commands::spawn_empty() {
  if (this->world_) {
    return EntityCommands(this, this->world_->spawn());
  }
  this->push([](World& world) { (void)world.spawn(); });
  return EntityCommands(this, entt::null);
}

template<typename... Components>
EntityCommands Commands::spawn(Components&&... components) {
  if (this->world_) {
    const auto entity = this->world_->spawn();
    if constexpr (sizeof...(Components) > 0) {
      this->insert(entity, std::forward<Components>(components)...);
    }
    return EntityCommands(this, entity);
  }
  auto values = std::make_tuple(std::forward<Components>(components)...);
  this->push([values = std::move(values)](World& world) mutable {
    std::apply(
      [&world](auto&&... unpacked) {
        (void)world.spawn(std::forward<decltype(unpacked)>(unpacked)...);
      },
      values
    );
  });
  return EntityCommands(this, entt::null);
}

inline EntityCommands Commands::entity(entt::entity entity) {
  return EntityCommands(this, entity);
}

} // namespace hierro
