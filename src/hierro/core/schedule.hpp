#pragma once

#include "hierro/core/commands.hpp"
#include "hierro/core/function.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/task_pool.hpp"
#include "hierro/core/world.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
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
  TransformPropagate,
  RenderExtract,
  Render,
  Last,
  Shutdown,
  Count,
};

using ScheduleId = entt::id_type;
using SystemSetId = entt::id_type;

template<typename Tag>
constexpr SystemSetId system_set_id() {
  return entt::type_hash<Tag>::value();
}

template<typename Label>
constexpr ScheduleId schedule_id() {
  return entt::type_hash<Label>::value();
}

namespace detail {
  template<Stage S>
  struct StageScheduleLabel {};
} // namespace detail

// Deterministic built-in ids. Each Stage owns a distinct label type, so these
// ids cannot collide with application-defined schedule labels.
constexpr ScheduleId stage_schedule_id(Stage stage) {
  switch (stage) {
    case Stage::Startup:
      return schedule_id<detail::StageScheduleLabel<Stage::Startup>>();
    case Stage::First:
      return schedule_id<detail::StageScheduleLabel<Stage::First>>();
    case Stage::PreUpdate:
      return schedule_id<detail::StageScheduleLabel<Stage::PreUpdate>>();
    case Stage::FixedUpdate:
      return schedule_id<detail::StageScheduleLabel<Stage::FixedUpdate>>();
    case Stage::Update:
      return schedule_id<detail::StageScheduleLabel<Stage::Update>>();
    case Stage::PostUpdate:
      return schedule_id<detail::StageScheduleLabel<Stage::PostUpdate>>();
    case Stage::TransformPropagate:
      return schedule_id<detail::StageScheduleLabel<Stage::TransformPropagate>>();
    case Stage::RenderExtract:
      return schedule_id<detail::StageScheduleLabel<Stage::RenderExtract>>();
    case Stage::Render:
      return schedule_id<detail::StageScheduleLabel<Stage::Render>>();
    case Stage::Last:
      return schedule_id<detail::StageScheduleLabel<Stage::Last>>();
    case Stage::Shutdown:
      return schedule_id<detail::StageScheduleLabel<Stage::Shutdown>>();
    case Stage::Count:
      break;
  }
  return 0;
}

constexpr ScheduleId schedule_id(Stage stage) {
  return stage_schedule_id(stage);
}

// Ordering for the per-frame schedules driven by Schedule::run_frame(). Startup
// and Shutdown are intentionally absent: they are lifecycle hooks owned by App.
class MainScheduleOrder {
public:
  MainScheduleOrder() :
    order_ {
      stage_schedule_id(Stage::First),
      stage_schedule_id(Stage::PreUpdate),
      stage_schedule_id(Stage::FixedUpdate),
      stage_schedule_id(Stage::Update),
      stage_schedule_id(Stage::PostUpdate),
      stage_schedule_id(Stage::TransformPropagate),
      stage_schedule_id(Stage::RenderExtract),
      stage_schedule_id(Stage::Render),
      stage_schedule_id(Stage::Last),
    } {}

  const std::vector<ScheduleId>& schedules() const {
    return this->order_;
  }

  bool contains(ScheduleId id) const {
    return std::find(this->order_.begin(), this->order_.end(), id) != this->order_.end();
  }

  bool insert_after(ScheduleId anchor, ScheduleId id) {
    return this->insert(anchor, id, true);
  }

  bool insert_before(ScheduleId anchor, ScheduleId id) {
    return this->insert(anchor, id, false);
  }

  bool insert_after(Stage anchor, ScheduleId id) {
    return this->insert_after(stage_schedule_id(anchor), id);
  }

  bool insert_before(Stage anchor, ScheduleId id) {
    return this->insert_before(stage_schedule_id(anchor), id);
  }

  template<typename Anchor, typename NewLabel>
  bool insert_after() {
    return this->insert_after(schedule_id<Anchor>(), schedule_id<NewLabel>());
  }

  template<typename Anchor, typename NewLabel>
  bool insert_before() {
    return this->insert_before(schedule_id<Anchor>(), schedule_id<NewLabel>());
  }

  template<Stage Anchor, typename NewLabel>
  bool insert_after() {
    return this->insert_after(Anchor, schedule_id<NewLabel>());
  }

  template<Stage Anchor, typename NewLabel>
  bool insert_before() {
    return this->insert_before(Anchor, schedule_id<NewLabel>());
  }

private:
  bool insert(ScheduleId anchor, ScheduleId id, bool after) {
    if (anchor == id || this->contains(id)) {
      return false;
    }
    const auto found = std::find(this->order_.begin(), this->order_.end(), anchor);
    if (found == this->order_.end()) {
      return false;
    }
    this->order_.insert(after ? std::next(found) : found, id);
    return true;
  }

  std::vector<ScheduleId> order_;
};

struct FixedTimeConfig {
  float step_seconds = 1.f / 60.f;
  uint32_t max_steps_per_frame = 4;
};

struct AccessSet {
  std::unordered_set<entt::id_type> reads;
  std::unordered_set<entt::id_type> writes;
  bool exclusive = true;

  bool conflicts_with(const AccessSet& other) const {
    if (this->exclusive || other.exclusive) {
      return true;
    }
    for (const auto id : this->writes) {
      if (other.reads.contains(id) || other.writes.contains(id)) {
        return true;
      }
    }
    for (const auto id : other.writes) {
      if (this->reads.contains(id)) {
        return true;
      }
    }
    return false;
  }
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

  template<typename Label, typename F>
  SystemBuilder add_system(F&& fn);

  template<typename F>
  SystemBuilder add_system(ScheduleId id, F&& fn);

  template<typename Tag>
  SetBuilder configure_set(Stage stage);

  template<typename Tag>
  SetBuilder configure_set(ScheduleId id);

  template<typename Label, typename Tag>
  SetBuilder configure_set();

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

  MainScheduleOrder& main_order() {
    return this->main_order_;
  }

  const MainScheduleOrder& main_order() const {
    return this->main_order_;
  }

  hierro::Status compile();
  hierro::Status run_stage(Stage stage, World& world);
  hierro::Status run_schedule(ScheduleId id, World& world);

  template<typename Label>
  hierro::Status run_schedule(World& world) {
    return this->run_schedule(schedule_id<Label>(), world);
  }

  hierro::Status run_frame(World& world);

private:
  struct SetConfig {
    std::vector<SystemSetId> before;
    std::vector<SystemSetId> after;
    std::vector<std::function<bool(const World&)>> run_if;
  };

  struct SystemNode {
    std::string name;
    ScheduleId schedule = 0;
    MoveOnlyFunction<hierro::Status(World&, Commands&)> call;
    AccessSet access;
    bool main_thread = false;
    bool uses_commands = false;
    std::vector<SystemSetId> sets;
    std::vector<SystemSetId> before_sets;
    std::vector<SystemSetId> after_sets;
    std::vector<std::string> before_systems;
    std::vector<std::string> after_systems;
    std::vector<std::function<bool(const World&)>> run_if;
  };

  struct CompiledSchedule {
    std::vector<std::vector<size_t>> levels;
    bool valid = false;
  };

  struct ScheduleStorage {
    std::vector<SystemNode> systems;
    CompiledSchedule compiled;
  };

  friend class SystemBuilder;
  friend class SetBuilder;

  SystemNode& node(ScheduleId id, size_t index);
  const SystemNode& node(ScheduleId id, size_t index) const;
  void invalidate();

  hierro::Status compile_schedule(ScheduleId id);
  hierro::Status run_compiled(ScheduleId id, World& world);
  bool condition_passes(ScheduleId id, size_t node_index, const World& world) const;

  std::unordered_map<ScheduleId, ScheduleStorage> schedules_;
  std::unordered_map<ScheduleId, std::unordered_map<SystemSetId, SetConfig>> sets_;
  MainScheduleOrder main_order_;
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
  template<typename Fn>
  SystemBuilder& run_if(Fn&& fn);

  template<typename... Ts>
  SystemBuilder& reads() {
    if (this->schedule_) {
      auto& access = this->schedule_->node(this->schedule_id_, this->index_).access;
      access.exclusive = false;
      (access.reads.insert(entt::type_hash<Ts>::value()), ...);
      this->schedule_->invalidate();
    }
    return *this;
  }

  template<typename... Ts>
  SystemBuilder& writes() {
    if (this->schedule_) {
      auto& access = this->schedule_->node(this->schedule_id_, this->index_).access;
      access.exclusive = false;
      (access.writes.insert(entt::type_hash<Ts>::value()), ...);
      this->schedule_->invalidate();
    }
    return *this;
  }

  SystemBuilder& main_thread();
  template<typename F>
  SystemBuilder add_system(Stage stage, F&& fn);

  template<typename Label, typename F>
  SystemBuilder add_system(F&& fn) {
    return this->add_system(schedule_id<Label>(), std::forward<F>(fn));
  }

  template<typename F>
  SystemBuilder add_system(ScheduleId id, F&& fn);

private:
  friend class Schedule;

  SystemBuilder(Schedule* schedule, ScheduleId schedule_id, size_t index) :
    schedule_(schedule),
    schedule_id_(schedule_id),
    index_(index) {}

  Schedule* schedule_ = nullptr;
  ScheduleId schedule_id_ = 0;
  size_t index_ = 0;
};

class SetBuilder {
public:
  SetBuilder() = default;

  template<typename Other>
  SetBuilder& before();
  template<typename Other>
  SetBuilder& after();
  template<typename Fn>
  SetBuilder& run_if(Fn&& fn);

private:
  friend class Schedule;

  SetBuilder(Schedule* schedule, ScheduleId schedule_id, SystemSetId id) :
    schedule_(schedule),
    schedule_id_(schedule_id),
    id_(id) {}

  Schedule* schedule_ = nullptr;
  ScheduleId schedule_id_ = 0;
  SystemSetId id_ = 0;
};

template<typename Tag>
SetBuilder Schedule::configure_set(Stage stage) {
  if (static_cast<size_t>(stage) >= static_cast<size_t>(Stage::Count)) {
    return {};
  }
  return this->configure_set<Tag>(stage_schedule_id(stage));
}

template<typename Label, typename F>
SystemBuilder Schedule::add_system(F&& fn) {
  return this->add_system(schedule_id<Label>(), std::forward<F>(fn));
}

template<typename Label, typename Tag>
SetBuilder Schedule::configure_set() {
  return this->configure_set<Tag>(schedule_id<Label>());
}

template<typename Tag>
SetBuilder Schedule::configure_set(ScheduleId id) {
  const SystemSetId set = system_set_id<Tag>();
  this->sets_[id].try_emplace(set);
  this->invalidate();
  return SetBuilder(this, id, set);
}

template<typename SetTag>
SystemBuilder& SystemBuilder::in_set() {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_)
      .sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename SetTag>
SystemBuilder& SystemBuilder::before() {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_)
      .before_sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename SetTag>
SystemBuilder& SystemBuilder::after() {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_)
      .after_sets.push_back(system_set_id<SetTag>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename Other>
SetBuilder& SetBuilder::before() {
  if (this->schedule_) {
    this->schedule_->sets_[this->schedule_id_][this->id_].before.push_back(system_set_id<Other>());
    this->schedule_->invalidate();
  }
  return *this;
}

template<typename Other>
SetBuilder& SetBuilder::after() {
  if (this->schedule_) {
    this->schedule_->sets_[this->schedule_id_][this->id_].after.push_back(system_set_id<Other>());
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro

#include "hierro/core/schedule_add_system.hpp"
