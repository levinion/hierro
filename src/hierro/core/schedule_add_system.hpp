#pragma once
#include <type_traits>

// Included by schedule.hpp after SystemBuilder has been declared.
namespace hierro {

template<typename F>
SystemBuilder Schedule::add_system(Stage stage, F&& fn) {
  if (static_cast<size_t>(stage) >= static_cast<size_t>(Stage::Count)) {
    return {};
  }
  return this->add_system(stage_schedule_id(stage), std::forward<F>(fn));
}

template<typename F>
SystemBuilder Schedule::add_system(ScheduleId id, F&& fn) {
  auto& systems = this->schedules_[id].systems;
  const size_t index = systems.size();
  SystemNode node;
  node.schedule = id;
  using Decayed = std::decay_t<F>;
  if constexpr (std::is_invocable_v<Decayed&, World&, Commands&>) {
    using Result = std::invoke_result_t<Decayed&, World&, Commands&>;
    static_assert(
      std::is_void_v<Result> || std::is_convertible_v<Result, hierro::Status>,
      "systems must return void or hierro::Status"
    );
    node.uses_commands = true;
    node.call = [fn = std::forward<F>(fn)](World& world, Commands& commands) mutable {
      if constexpr (std::is_void_v<Result>) {
        fn(world, commands);
        return hierro::Ok();
      } else {
        return fn(world, commands);
      }
    };
  } else if constexpr (std::is_invocable_v<Decayed&, World&>) {
    using Result = std::invoke_result_t<Decayed&, World&>;
    static_assert(
      std::is_void_v<Result> || std::is_convertible_v<Result, hierro::Status>,
      "systems must return void or hierro::Status"
    );
    node.call = [fn = std::forward<F>(fn)](World& world, Commands&) mutable {
      if constexpr (std::is_void_v<Result>) {
        fn(world);
        return hierro::Ok();
      } else {
        return fn(world);
      }
    };
  } else {
    static_assert(
      std::is_invocable_v<Decayed&, World&, Commands&> || std::is_invocable_v<Decayed&, World&>,
      "systems must accept (World&) or (World&, Commands&)"
    );
  }
  systems.push_back(std::move(node));
  this->invalidate();
  return SystemBuilder(this, id, index);
}

namespace detail {
  template<typename Fn>
  std::function<bool(const World&)> make_condition(Fn&& fn) {
    return [fn = std::forward<Fn>(fn)](const World& world) mutable -> bool {
      if constexpr (std::is_invocable_v<Fn&, const World&>) {
        return static_cast<bool>(fn(world));
      } else if constexpr (std::is_invocable_v<Fn&, World&>) {
        return static_cast<bool>(fn(const_cast<World&>(world)));
      } else {
        return static_cast<bool>(fn());
      }
    };
  }
} // namespace detail

template<typename F>
SystemBuilder SystemBuilder::add_system(Stage stage, F&& fn) {
  if (!this->schedule_) {
    return {};
  }
  return this->schedule_->add_system(stage, std::forward<F>(fn));
}

template<typename F>
SystemBuilder SystemBuilder::add_system(ScheduleId id, F&& fn) {
  if (!this->schedule_) {
    return {};
  }
  return this->schedule_->add_system(id, std::forward<F>(fn));
}

template<typename F>
SystemBuilder SystemBuilder::then(F&& fn) {
  if (!this->schedule_) {
    return {};
  }
  SystemBuilder next = this->schedule_->add_system(this->schedule_id_, std::forward<F>(fn));
  next.after(this->id());
  return next;
}

template<typename Fn>
SystemBuilder& SystemBuilder::run_if(Fn&& fn) {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_)
      .run_if.push_back(detail::make_condition(std::forward<Fn>(fn)));
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename Fn>
SetBuilder& SetBuilder::run_if(Fn&& fn) {
  if (this->schedule_) {
    this->schedule_->sets_[this->schedule_id_][this->id_].run_if.push_back(
      detail::make_condition(std::forward<Fn>(fn))
    );
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro
