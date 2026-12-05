#pragma once

#include "hierro/core/commands.hpp"
#include "hierro/core/function.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/system_param.hpp"
#include "hierro/core/task_pool.hpp"
#include "hierro/core/world.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

enum class Stage : uint8_t {
  Startup = 0,
  First,
  PreUpdate,
  FixedUpdate,
  Update,
  PostUpdate,
  RenderExtract,
  Render,
  Last,
  Count,
};

using SystemFn = std::function<hierro::Status(World&)>;
using SystemSetId = entt::id_type;

template<typename Tag>
constexpr SystemSetId system_set_id() {
  return entt::type_hash<Tag>::value();
}

struct FixedTimeConfig {
  float step_seconds = 1.f / 60.f;
  uint32_t max_steps_per_frame = 4;
};

template<typename T>
std::function<bool(const World&)> resource_exists() {
  return [](const World& world) { return world.template has_resource<T>(); };
}

class SystemBuilder;
class SetBuilder;

class Schedule {
public:
  Schedule() = default;
  Schedule(const Schedule&) = delete;
  Schedule& operator=(const Schedule&) = delete;

  template<typename F>
  SystemBuilder add_system(Stage stage, F&& fn);

  template<typename Tag>
  SetBuilder configure_set(Stage stage);

  void set_parallel(bool enabled) {
    this->parallel_ = enabled;
    this->compiled_ = false;
  }

  bool parallel() const {
    return this->parallel_;
  }

  void set_task_pool(TaskPool* pool) {
    this->task_pool_ = pool;
  }

  TaskPool* task_pool() const {
    return this->task_pool_;
  }

  void set_fixed_time(FixedTimeConfig config) {
    this->fixed_time_ = config;
  }

  FixedTimeConfig fixed_time() const {
    return this->fixed_time_;
  }

  hierro::Status compile();
  hierro::Status run_stage(Stage stage, World& world);
  hierro::Status run_frame(World& world);

private:
  struct SetConfig {
    Stage stage = Stage::Startup;
    std::vector<SystemSetId> before;
    std::vector<SystemSetId> after;
    std::vector<std::function<bool(const World&)>> run_if;
  };

  struct SystemNode {
    std::string name;
    Stage stage = Stage::Startup;
    MoveOnlyFunction<hierro::Status(World&, Commands&)> call;
    AccessSet access;
    bool main_thread = false;
    bool exclusive = false;
    bool uses_commands = false;
    std::vector<SystemSetId> sets;
    std::vector<SystemSetId> before_sets;
    std::vector<SystemSetId> after_sets;
    std::vector<std::string> before_systems;
    std::vector<std::string> after_systems;
    std::vector<std::function<bool(const World&)>> run_if;
  };

  struct CompiledStage {
    std::vector<std::vector<size_t>> levels;
    bool valid = false;
  };

  friend class SystemBuilder;
  friend class SetBuilder;

  SystemNode& node(Stage stage, size_t index);
  const SystemNode& node(Stage stage, size_t index) const;
  void invalidate();

  hierro::Status compile_stage(size_t stage_index);
  hierro::Status run_compiled(size_t stage_index, World& world);
  bool condition_passes(size_t stage_index, size_t node_index, const World& world) const;

  static constexpr size_t kStageCount = static_cast<size_t>(Stage::Count);
  std::array<std::vector<SystemNode>, kStageCount> systems_;
  std::array<CompiledStage, kStageCount> compiled_stages_;
  std::unordered_map<SystemSetId, SetConfig> sets_;
  bool compiled_ = false;
  bool parallel_ = false;
  TaskPool* task_pool_ = nullptr;
  FixedTimeConfig fixed_time_;
  double fixed_accumulator_ = 0.0;
  std::vector<uint8_t> run_mask_;
};

class SystemBuilder {
public:
  SystemBuilder() = default;

  SystemBuilder& named(std::string name);
  template<typename SetTag>
  SystemBuilder& in_set();
  template<typename SetTag>
  SystemBuilder& before();
  template<typename SetTag>
  SystemBuilder& after();
  SystemBuilder& before_system(std::string_view name);
  SystemBuilder& after_system(std::string_view name);
  SystemBuilder& run_if(std::function<bool(const World&)> condition);

  template<typename Fn>
    requires std::is_invocable_v<Fn&, const World&>
  SystemBuilder& run_if(Fn&& fn) {
    return this->run_if(std::function<bool(const World&)>(std::forward<Fn>(fn)));
  }

  template<typename Fn>
    requires(!std::is_invocable_v<Fn&, const World&> && std::is_invocable_v<Fn&, World&>)
  SystemBuilder& run_if(Fn&& fn) {
    return this->run_if(
      std::function<bool(const World&)>([fn = std::forward<Fn>(fn)](const World& world) mutable {
        return static_cast<bool>(fn(const_cast<World&>(world)));
      })
    );
  }

  template<typename Fn>
    requires(
      !std::is_invocable_v<Fn&, const World&> && !std::is_invocable_v<Fn&, World&>
      && std::is_invocable_v<Fn&>
    )
  SystemBuilder& run_if(Fn&& fn) {
    return this->run_if(
      std::function<bool(const World&)>([fn = std::forward<Fn>(fn)](const World&) mutable {
        return static_cast<bool>(fn());
      })
    );
  }

  SystemBuilder& main_thread();

  template<typename F>
  SystemBuilder add_system(Stage stage, F&& fn) {
    if (!this->schedule_) {
      return {};
    }
    return this->schedule_->add_system(stage, std::forward<F>(fn));
  }

private:
  friend class Schedule;

  SystemBuilder(Schedule* schedule, Stage stage, size_t index) :
    schedule_(schedule),
    stage_(stage),
    index_(index) {}

  Schedule* schedule_ = nullptr;
  Stage stage_ = Stage::Startup;
  size_t index_ = 0;
};

class SetBuilder {
public:
  SetBuilder() = default;

  template<typename Other>
  SetBuilder& before();
  template<typename Other>
  SetBuilder& after();
  SetBuilder& run_if(std::function<bool(const World&)> condition);

  template<typename Fn>
    requires std::is_invocable_v<Fn&, const World&>
  SetBuilder& run_if(Fn&& fn) {
    return this->run_if(std::function<bool(const World&)>(std::forward<Fn>(fn)));
  }

  template<typename Fn>
    requires(!std::is_invocable_v<Fn&, const World&> && std::is_invocable_v<Fn&, World&>)
  SetBuilder& run_if(Fn&& fn) {
    return this->run_if(
      std::function<bool(const World&)>([fn = std::forward<Fn>(fn)](const World& world) mutable {
        return static_cast<bool>(fn(const_cast<World&>(world)));
      })
    );
  }

  template<typename Fn>
    requires(
      !std::is_invocable_v<Fn&, const World&> && !std::is_invocable_v<Fn&, World&>
      && std::is_invocable_v<Fn&>
    )
  SetBuilder& run_if(Fn&& fn) {
    return this->run_if(
      std::function<bool(const World&)>([fn = std::forward<Fn>(fn)](const World&) mutable {
        return static_cast<bool>(fn());
      })
    );
  }

private:
  friend class Schedule;

  SetBuilder(Schedule* schedule, SystemSetId id) : schedule_(schedule), id_(id) {}

  Schedule* schedule_ = nullptr;
  SystemSetId id_ = 0;
};

// Parameter trait helpers.
template<typename T>
struct SystemFunctionTraits;

template<typename R, typename... Args>
struct SystemFunctionTraits<R(Args...)> {
  using Result = R;
  using ArgsTuple = std::tuple<Args...>;
};

template<typename R, typename... Args>
struct SystemFunctionTraits<R (*)(Args...)>: SystemFunctionTraits<R(Args...)> {};

template<typename R, typename... Args>
struct SystemFunctionTraits<R (*)(Args...) noexcept>: SystemFunctionTraits<R(Args...)> {};

template<typename C, typename R, typename... Args>
struct SystemFunctionTraits<R (C::*)(Args...)>: SystemFunctionTraits<R(Args...)> {};

template<typename C, typename R, typename... Args>
struct SystemFunctionTraits<R (C::*)(Args...) noexcept>: SystemFunctionTraits<R(Args...)> {};

template<typename C, typename R, typename... Args>
struct SystemFunctionTraits<R (C::*)(Args...) const>: SystemFunctionTraits<R(Args...)> {};

template<typename C, typename R, typename... Args>
struct SystemFunctionTraits<R (C::*)(Args...) const noexcept>: SystemFunctionTraits<R(Args...)> {};

template<typename F>
  requires std::is_class_v<std::decay_t<F>> && requires { &std::decay_t<F>::operator(); }
struct SystemFunctionTraits<F>: SystemFunctionTraits<decltype(&std::decay_t<F>::operator())> {};

namespace detail {
  template<typename Tuple, size_t... I>
  auto make_param_state(std::index_sequence<I...>) {
    using StateTuple = std::tuple<ParamStateType<std::tuple_element_t<I, Tuple>>...>;
    return StateTuple { ParamState<ParamType<std::tuple_element_t<I, Tuple>>>::make()... };
  }

  template<typename Tuple, typename State, size_t... I>
  auto make_system_params(World& world, State& state, std::index_sequence<I...>) {
    return std::tuple<ParamType<std::tuple_element_t<I, Tuple>>...> {
      make_param_with_state<ParamType<std::tuple_element_t<I, Tuple>>>(world, std::get<I>(state))...
    };
  }

  template<typename Tuple, typename Params, size_t... I>
  bool params_available(const Params& params, std::index_sequence<I...>) {
    return (
      ParamTraits<ParamType<std::tuple_element_t<I, Tuple>>>::available(std::get<I>(params)) && ...
    );
  }

  template<typename F, typename Tuple, typename Params, size_t... I>
  hierro::Status invoke_system(F& fn, Params& params, std::index_sequence<I...>) {
    using R = std::invoke_result_t<F&, std::tuple_element_t<I, Tuple>...>;
    if constexpr (std::is_void_v<R>) {
      std::invoke(fn, std::get<I>(params)...);
      return hierro::Ok();
    } else {
      return std::invoke(fn, std::get<I>(params)...);
    }
  }

  template<typename Tuple, typename Params, size_t... I>
  void append_commands(Params& params, Commands& target, std::index_sequence<I...>) {
    auto append = [&target](auto& param) {
      using T = std::remove_cvref_t<decltype(param)>;
      if constexpr (std::is_same_v<T, Commands>) {
        target.append(std::move(param));
      }
    };
    (append(std::get<I>(params)), ...);
  }
} // namespace detail

template<typename F>
SystemBuilder Schedule::add_system(Stage stage, F&& fn) {
  if (static_cast<size_t>(stage) >= kStageCount) {
    return {};
  }
  auto& systems = this->systems_[static_cast<size_t>(stage)];
  const size_t index = systems.size();
  SystemNode node;
  node.stage = stage;
  using Decayed = std::decay_t<F>;
  if constexpr (std::is_invocable_v<Decayed&, World&>) {
    using Result = std::invoke_result_t<Decayed&, World&>;
    static_assert(
      std::is_void_v<Result> || std::is_convertible_v<Result, hierro::Status>,
      "systems must return void or hierro::Status"
    );
    node.access.exclusive = true;
    node.exclusive = true;
    node.main_thread = true;
    node.call = [fn = std::forward<F>(fn)](World& world, Commands&) mutable -> hierro::Status {
      if constexpr (std::is_void_v<Result>) {
        fn(world);
        return hierro::Ok();
      } else {
        return fn(world);
      }
    };
  } else {
    using Traits = SystemFunctionTraits<Decayed>;
    using ArgsTuple = typename Traits::ArgsTuple;
    constexpr size_t count = std::tuple_size_v<ArgsTuple>;
    using Indices = std::make_index_sequence<count>;
    AccessSet access;
    [&]<size_t... I>(std::index_sequence<I...>) {
      (access.merge(ParamTraits<ParamType<std::tuple_element_t<I, ArgsTuple>>>::access()), ...);
    }(Indices {});
    node.access = access;
    node.uses_commands = access.uses_commands;
    auto param_state = detail::make_param_state<ArgsTuple>(Indices {});
    node.call = [fn = std::forward<F>(fn), param_state = std::move(param_state)](
                  World& world,
                  Commands& commands
                ) mutable -> hierro::Status {
      auto params = detail::make_system_params<ArgsTuple>(world, param_state, Indices {});
      if (!detail::params_available<ArgsTuple>(params, Indices {})) {
        return hierro::FailedPrecondition("required system resource is not registered");
      }
      const auto status = detail::invoke_system<Decayed, ArgsTuple>(fn, params, Indices {});
      if (status) {
        detail::append_commands<ArgsTuple>(params, commands, Indices {});
      }
      return status;
    };
  }
  systems.push_back(std::move(node));
  this->invalidate();
  return SystemBuilder(this, stage, index);
}

template<typename Tag>
SetBuilder Schedule::configure_set(Stage stage) {
  const SystemSetId id = system_set_id<Tag>();
  auto& config = this->sets_[id];
  config.stage = stage;
  this->invalidate();
  return SetBuilder(this, id);
}

inline SystemBuilder& SystemBuilder::named(std::string name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).name = std::move(name);
    this->schedule_->invalidate();
  }
  return *this;
}

inline SystemBuilder& SystemBuilder::before_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).before_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

inline SystemBuilder& SystemBuilder::after_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).after_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

inline SystemBuilder& SystemBuilder::run_if(std::function<bool(const World&)> condition) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).run_if.push_back(std::move(condition));
    this->schedule_->invalidate();
  }
  return *this;
}

inline SystemBuilder& SystemBuilder::main_thread() {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).main_thread = true;
    this->schedule_->invalidate();
  }
  return *this;
}

inline SetBuilder& SetBuilder::run_if(std::function<bool(const World&)> condition) {
  if (this->schedule_) {
    this->schedule_->sets_[this->id_].run_if.push_back(std::move(condition));
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename SetTag>
SystemBuilder& SystemBuilder::in_set() {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename SetTag>
SystemBuilder& SystemBuilder::before() {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_)
      .before_sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename SetTag>
SystemBuilder& SystemBuilder::after() {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).after_sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename Other>
SetBuilder& SetBuilder::before() {
  if (this->schedule_) {
    this->schedule_->sets_[this->id_].before.push_back(system_set_id<Other>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename Other>
SetBuilder& SetBuilder::after() {
  if (this->schedule_) {
    this->schedule_->sets_[this->id_].after.push_back(system_set_id<Other>());
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro
