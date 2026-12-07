#pragma once

#include "hierro/core/commands.hpp"
#include "hierro/core/function.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/task_pool.hpp"
#include "hierro/core/world.hpp"
#include <array>
#include <functional>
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
  Count,
};

using SystemSetId = entt::id_type;

template<typename Tag>
constexpr SystemSetId system_set_id() {
  return entt::type_hash<Tag>::value();
}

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
  template<typename Fn>
  SystemBuilder& run_if(Fn&& fn);

  template<typename... Ts>
  SystemBuilder& reads() {
    if (this->schedule_) {
      auto& access = this->schedule_->node(this->stage_, this->index_).access;
      access.exclusive = false;
      (access.reads.insert(entt::type_hash<Ts>::value()), ...);
      this->schedule_->invalidate();
    }
    return *this;
  }

  template<typename... Ts>
  SystemBuilder& writes() {
    if (this->schedule_) {
      auto& access = this->schedule_->node(this->stage_, this->index_).access;
      access.exclusive = false;
      (access.writes.insert(entt::type_hash<Ts>::value()), ...);
      this->schedule_->invalidate();
    }
    return *this;
  }

  SystemBuilder& main_thread();
  template<typename F>
  SystemBuilder add_system(Stage stage, F&& fn);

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
  template<typename Fn>
  SetBuilder& run_if(Fn&& fn);

private:
  friend class Schedule;

  SetBuilder(Schedule* schedule, SystemSetId id) : schedule_(schedule), id_(id) {}

  Schedule* schedule_ = nullptr;
  SystemSetId id_ = 0;
};

template<typename Tag>
SetBuilder Schedule::configure_set(Stage stage) {
  const SystemSetId id = system_set_id<Tag>();
  auto& config = this->sets_[id];
  config.stage = stage;
  this->invalidate();
  return SetBuilder(this, id);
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

#include "hierro/core/schedule_add_system.hpp"
