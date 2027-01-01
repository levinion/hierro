#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/ecs/world.hpp"
#include <functional>
#include <type_traits>
#include <optional>
#include <utility>
#include <vector>

namespace hierro {

template<typename S>
class State {
public:
  explicit State(S initial = S {}) : value_(initial) {}

  S get() const {
    return this->value_;
  }

  void set(S value) {
    this->value_ = value;
  }

  void set_internal(S value) {
    this->value_ = value;
  }

private:
  S value_;
};

template<typename S>
struct StateTransitionEvent {
  std::optional<S> exited;
  std::optional<S> entered;
};

template<typename S>
class NextState {
public:
  void set(S next) {
    this->pending_ = std::move(next);
    this->force_ = false;
  }

  void force_set(S next) {
    this->pending_ = std::move(next);
    this->force_ = true;
  }

  bool has_pending() const {
    return this->pending_.has_value();
  }

  bool forced() const {
    return this->force_;
  }

  S take() {
    S value = std::move(*this->pending_);
    this->pending_.reset();
    this->force_ = false;
    return value;
  }

private:
  std::optional<S> pending_;
  bool force_ = false;
};

template<typename S>
struct StateHooks {
  bool started = false;
  std::vector<std::pair<S, std::function<hierro::Status(World&)>>> on_enter;
  std::vector<std::pair<S, std::function<hierro::Status(World&)>>> on_exit;
};

// Marks an entity as belonging to a state. All entities carrying the outgoing
// state are despawned recursively when the state machine leaves it.
template<typename S>
struct StateScoped {
  S state;
};

template<typename Fn>
std::function<hierro::Status(World&)> make_state_callback(Fn&& fn) {
  return [fn = std::forward<Fn>(fn)](World& world) mutable -> hierro::Status {
    if constexpr (std::is_invocable_v<Fn&, World&>) {
      using R = std::invoke_result_t<Fn&, World&>;
      if constexpr (std::is_void_v<R>) {
        fn(world);
        return hierro::Ok();
      } else {
        return fn(world);
      }
    } else if constexpr (std::is_invocable_v<Fn&, const World&>) {
      using R = std::invoke_result_t<Fn&, const World&>;
      if constexpr (std::is_void_v<R>) {
        fn(std::as_const(world));
        return hierro::Ok();
      } else {
        return fn(std::as_const(world));
      }
    } else {
      using NoArgR = std::invoke_result_t<Fn&>;
      if constexpr (std::is_void_v<NoArgR>) {
        fn();
        return hierro::Ok();
      } else {
        return fn();
      }
    }
  };
}

template<typename S>
void despawn_state_scoped(World& world, const S& state) {
  auto view = world.registry().view<StateScoped<S>>();
  std::vector<entt::entity> entities;
  for (const auto entity : view) {
    if (view.template get<StateScoped<S>>(entity).state == state) {
      entities.push_back(entity);
    }
  }
  for (const auto entity : entities) {
    world.despawn_recursive(entity);
  }
}

template<typename S>
hierro::Status emit_state_enter(World& world, std::optional<S> exited, S entered) {
  if (auto* hooks = world.try_resource<StateHooks<S>>()) {
    for (const auto& [value, callback] : hooks->on_enter) {
      if (value == entered) {
        HIERRO_RETURN_IF_ERROR(callback(world));
      }
    }
  }
  StateTransitionEvent<S> event { std::move(exited), std::move(entered) };
  world.send_event(event);
  world.trigger(event);
  return hierro::Ok();
}

template<typename S>
hierro::Status run_state_startup(World& world) {
  auto& hooks = world.ensure_resource<StateHooks<S>>();
  if (hooks.started) {
    return hierro::Ok();
  }
  auto* state = world.try_resource<State<S>>();
  if (!state) {
    return hierro::FailedPrecondition("state resource is not registered");
  }
  hooks.started = true;
  return emit_state_enter<S>(world, std::nullopt, state->get());
}

template<typename S>
hierro::Status run_state_transition(World& world) {
  auto* next = world.try_resource<NextState<S>>();
  if (!next || !next->has_pending()) {
    return hierro::Ok();
  }
  auto* state = world.try_resource<State<S>>();
  if (!state) {
    return hierro::FailedPrecondition("state resource is not registered");
  }
  const S old_state = state->get();
  const bool force = next->forced();
  const S new_state = next->take();
  if (!force && new_state == old_state) {
    return hierro::Ok();
  }
  if (auto* hooks = world.try_resource<StateHooks<S>>()) {
    for (const auto& [value, callback] : hooks->on_exit) {
      if (value == old_state) {
        HIERRO_RETURN_IF_ERROR(callback(world));
      }
    }
  }
  despawn_state_scoped(world, old_state);
  state->set_internal(new_state);
  return emit_state_enter<S>(world, old_state, new_state);
}

template<typename S>
std::function<bool(const World&)> in_state(S value) {
  return [value](const World& world) {
    const auto* state = world.try_resource<State<S>>();
    return state && state->get() == value;
  };
}

template<typename S>
std::function<bool(const World&)> state_changed() {
  return [](const World& world) {
    const auto* events = world.try_resource<Events<StateTransitionEvent<S>>>();
    return events && !events->empty();
  };
}

} // namespace hierro
