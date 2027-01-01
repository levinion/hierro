#pragma once

#include "hierro/core/ecs/events.hpp"
#include "hierro/core/base/function.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/ecs/schedule.hpp"
#include "hierro/core/ecs/state.hpp"
#include "hierro/core/base/task_pool.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/core/base/status.hpp"
#include <concepts>
#include <memory>
#include <optional>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

class App;
class PluginGroupBuilder;

using AppRunner = MoveOnlyFunction<hierro::Status(App&)>;

class App {
public:
  App();
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;
  App(App&&) = delete;
  App& operator=(App&&) = delete;

  World& world() {
    return this->world_;
  }

  const World& world() const {
    return this->world_;
  }

  template<typename T, typename... Args>
  App& insert_resource(Args&&... args) {
    this->world_.insert_resource<T>(std::forward<Args>(args)...);
    return *this;
  }

  template<typename T>
  App& add_event() {
    if (!this->event_hashes_.insert(entt::type_hash<T>::value()).second) {
      return *this;
    }
    this->world_.ensure_resource<Events<T>>();
    this->schedule_.add_system(Stage::First, [](World& world) -> hierro::Status {
      if (auto* events = world.try_resource<Events<T>>()) {
        events->update();
      }
      return hierro::Ok();
    });
    return *this;
  }

  template<typename F>
  SystemBuilder add_system(Stage stage, F&& fn) {
    return this->schedule_.add_system(stage, std::forward<F>(fn));
  }

  template<typename Label, typename F>
  SystemBuilder add_system(F&& fn) {
    return this->schedule_.add_system<Label>(std::forward<F>(fn));
  }

  template<typename F>
  SystemBuilder add_system(ScheduleId id, F&& fn) {
    return this->schedule_.add_system(id, std::forward<F>(fn));
  }

  template<SystemSetTag Tag>
  SetBuilder configure_set(Stage stage) {
    return this->schedule_.configure_set<Tag>(stage);
  }

  template<SystemSetTag Tag>
  SetBuilder configure_set(ScheduleId id) {
    return this->schedule_.configure_set<Tag>(id);
  }

  template<typename Label, SystemSetTag Tag>
  SetBuilder configure_set() {
    return this->schedule_.configure_set<Label, Tag>();
  }

  MainScheduleOrder& main_schedule_order() {
    return this->schedule_.main_order();
  }

  const MainScheduleOrder& main_schedule_order() const {
    return this->schedule_.main_order();
  }

  hierro::Status run_schedule(ScheduleId id) {
    return this->schedule_.run_schedule(id, this->world_);
  }

  hierro::Status run_schedule(ScheduleId id, World& world) {
    return this->schedule_.run_schedule(id, world);
  }

  template<typename Label>
  hierro::Status run_schedule() {
    return this->schedule_.run_schedule<Label>(this->world_);
  }

  template<typename Label>
  hierro::Status run_schedule(World& world) {
    return this->schedule_.run_schedule<Label>(world);
  }

  // Takes over App::run(). Shutdown still runs after the runner returns.
  App& set_runner(AppRunner runner) {
    this->runner_ = std::move(runner);
    return *this;
  }

  App& set_fixed_time(FixedTimeConfig config) {
    this->schedule_.set_fixed_time(config);
    return *this;
  }

  Schedule& schedule() {
    return this->schedule_;
  }

  const Schedule& schedule() const {
    return this->schedule_;
  }

  TaskPool& task_pool() {
    return this->task_pool_;
  }

  const TaskPool& task_pool() const {
    return this->task_pool_;
  }

  template<typename S>
  App& add_state(S initial = S {}) {
    const auto id = entt::type_hash<S>::value();
    if (!this->state_hashes_.insert(id).second) {
      return *this;
    }
    if (!this->world_.has_resource<State<S>>()) {
      this->world_.insert_resource<State<S>>(initial);
    }
    this->world_.ensure_resource<NextState<S>>();
    this->world_.ensure_resource<StateHooks<S>>();
    this->add_event<StateTransitionEvent<S>>();
    this->schedule_.add_system(Stage::Startup, [](World& world) -> hierro::Status {
      return run_state_startup<S>(world);
    });
    this->schedule_.add_system(Stage::PreUpdate, [](World& world) -> hierro::Status {
      return run_state_transition<S>(world);
    });
    return *this;
  }

  template<typename S>
  App& init_state(S initial = S {}) {
    return this->add_state<S>(std::move(initial));
  }

  template<typename S, typename Fn>
  App& add_on_enter(S state, Fn&& fn) {
    auto& hooks = this->world_.ensure_resource<StateHooks<S>>();
    hooks.on_enter.emplace_back(state, make_state_callback(std::forward<Fn>(fn)));
    return *this;
  }

  template<typename S, typename Fn>
  App& add_on_exit(S state, Fn&& fn) {
    auto& hooks = this->world_.ensure_resource<StateHooks<S>>();
    hooks.on_exit.emplace_back(state, make_state_callback(std::forward<Fn>(fn)));
    return *this;
  }

  template<typename P>
  bool has_plugin() const {
    return this->plugin_hashes_.contains(entt::type_hash<P>::value());
  }

  template<typename P, typename... Args>
    requires std::derived_from<P, Plugin>
  App& add_plugin(Args&&... args) {
    if (this->finished_ || this->building_) {
      if (!this->init_error_) {
        this->init_error_ = hierro::Error {
          hierro::Code::FailedPrecondition,
          "cannot add a plugin after finish or during plugin construction",
        };
      }
      return *this;
    }
    const auto hash = plugin_id<P>();
    if (!this->plugin_hashes_.insert(hash).second) {
      if (!this->init_error_) {
        this->init_error_ =
          hierro::Error { hierro::Code::InvalidArgument, "plugin already registered" };
      }
      return *this;
    }
    this->plugins_.push_back(
      PendingPlugin { hash, std::make_unique<P>(std::forward<Args>(args)...) }
    );
    return *this;
  }

  // Registers an already-created plugin. Used by PluginGroupBuilder.
  App& add_plugin_instance(PluginId id, std::unique_ptr<Plugin> plugin);

  App& add_plugins(PluginGroupBuilder&& builder);

  template<typename G>
  App& add_plugins(const G& group) {
    auto builder = group.build();
    return this->add_plugins(std::move(builder));
  }

  // Expands groups, validates dependencies, topologically orders plugins,
  // and builds them exactly once. Idempotent.
  hierro::Status finish();

  hierro::Status update();
  hierro::Status run();
  // Runs the Shutdown schedule once; safe to call multiple times.
  hierro::Status shutdown();
  bool should_exit() const;

private:
  struct PendingPlugin {
    PluginId id = 0;
    std::unique_ptr<Plugin> plugin;
    bool expanded = false;
  };

  World world_;
  TaskPool task_pool_;
  Schedule schedule_;
  AppRunner runner_;
  std::vector<PendingPlugin> plugins_;
  std::unordered_set<PluginId> plugin_hashes_;
  std::unordered_set<entt::id_type> event_hashes_;
  std::unordered_set<entt::id_type> state_hashes_;
  std::optional<hierro::Error> init_error_;
  bool started_ = false;
  bool finished_ = false;
  bool building_ = false;
  bool shutdown_ = false;
};

} // namespace hierro
