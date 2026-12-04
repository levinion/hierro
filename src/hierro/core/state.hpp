#pragma once

#include "hierro/core/status.hpp"
#include "hierro/core/world.hpp"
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
class NextState {
public:
  void set(S next) {
    this->pending_ = next;
  }

  bool has_pending() const {
    return this->pending_.has_value();
  }

  S take() {
    S value = *this->pending_;
    this->pending_.reset();
    return value;
  }

private:
  std::optional<S> pending_;
};

template<typename S>
struct StateHooks {
  std::vector<std::pair<S, std::function<hierro::Status(World&)>>> on_enter;
  std::vector<std::pair<S, std::function<hierro::Status(World&)>>> on_exit;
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
  const S new_state = next->take();
  if (auto* hooks = world.try_resource<StateHooks<S>>()) {
    for (const auto& [value, callback] : hooks->on_exit) {
      if (value == old_state) {
        RETURN_IF_ERROR(callback(world));
      }
    }
  }
  state->set_internal(new_state);
  if (auto* hooks = world.try_resource<StateHooks<S>>()) {
    for (const auto& [value, callback] : hooks->on_enter) {
      if (value == new_state) {
        RETURN_IF_ERROR(callback(world));
      }
    }
  }
  return hierro::Ok();
}

template<typename S>
std::function<bool(const World&)> in_state(S value) {
  return [value](const World& world) {
    const auto* state = world.try_resource<State<S>>();
    return state && state->get() == value;
  };
}

} // namespace hierro
