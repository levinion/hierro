#pragma once

#include "hierro/core/function.hpp"
#include "hierro/core/world.hpp"
#include <entt/entt.hpp>
#include <cstddef>
#include <tuple>
#include <utility>
#include <vector>

namespace hierro {

// Per-system deferred structural changes. Commands never touch the registry
// while systems are running; Schedule flushes them at synchronization points.
class Commands {
public:
  using CommandFn = MoveOnlyFunction<void(World&)>;

  Commands() = default;

  explicit Commands(World* world) : world_(world) {}

  Commands(const Commands&) = delete;
  Commands& operator=(const Commands&) = delete;
  Commands(Commands&&) noexcept = default;
  Commands& operator=(Commands&&) noexcept = default;

  template<typename... Components>
  entt::entity spawn(Components&&... components) {
    auto values = std::make_tuple(std::forward<Components>(components)...);
    this->push([values = std::move(values)](World& world) mutable {
      std::apply(
        [&world](auto&&... args) { world.spawn(std::forward<decltype(args)>(args)...); },
        values
      );
    });
    return entt::null;
  }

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
    auto values = std::make_tuple(std::forward<Args>(args)...);
    this->push([entity, values = std::move(values)](World& world) mutable {
      if (world.registry().valid(entity)) {
        std::apply(
          [&world, entity](auto&&... unpacked) {
            world.registry().emplace<T>(entity, std::forward<decltype(unpacked)>(unpacked)...);
          },
          values
        );
      }
    });
  }

  template<typename T>
  void remove(entt::entity entity) {
    this->push([entity](World& world) {
      if (world.registry().valid(entity)) {
        world.registry().remove<T>(entity);
      }
    });
  }

  template<typename E>
  void trigger(E event) {
    this->push([event = std::move(event)](World& world) { world.trigger(event); });
  }

  template<typename E>
  void trigger(entt::entity target, E event) {
    this->push([target, event = std::move(event)](World& world) {
      if (target == entt::null || world.valid(target)) {
        world.trigger(target, event);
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
  World* world_ = nullptr;
  std::vector<CommandFn> commands_;
};

} // namespace hierro
