#include "hierro/core/schedule.hpp"
#include "hierro/core/time.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace hierro {
namespace {
  bool valid_stage(Stage stage) {
    return static_cast<size_t>(stage) < static_cast<size_t>(Stage::Count);
  }
} // namespace

Schedule::SystemNode& Schedule::node(ScheduleId id, size_t index) {
  return this->schedules_[id].systems[index];
}

const Schedule::SystemNode& Schedule::node(ScheduleId id, size_t index) const {
  const auto found = this->schedules_.find(id);
  if (found == this->schedules_.end() || index >= found->second.systems.size()) {
    static const SystemNode empty;
    return empty;
  }
  return found->second.systems[index];
}

void Schedule::invalidate() {
  this->compiled_ = false;
  for (auto& entry : this->schedules_) {
    entry.second.compiled = {};
  }
}

hierro::Status Schedule::compile_schedule(ScheduleId id) {
  const auto storage_it = this->schedules_.find(id);
  if (storage_it == this->schedules_.end()) {
    return hierro::Ok();
  }
  auto& nodes = storage_it->second.systems;
  auto& compiled = storage_it->second.compiled;
  const size_t count = nodes.size();
  std::vector<std::unordered_set<size_t>> outgoing(count);
  std::vector<uint32_t> indegree(count, 0);
  const auto add_edge = [&](size_t from, size_t to) {
    if (from == to) {
      return;
    }
    if (outgoing[from].insert(to).second) {
      ++indegree[to];
    }
  };

  std::unordered_map<SystemSetId, std::vector<size_t>> set_members;
  std::unordered_map<std::string, size_t> by_name;
  for (size_t i = 0; i < count; ++i) {
    if (!nodes[i].name.empty()) {
      by_name.emplace(nodes[i].name, i);
    }
    for (const auto set : nodes[i].sets) {
      set_members[set].push_back(i);
    }
  }

  for (size_t i = 0; i < count; ++i) {
    for (const auto& name : nodes[i].before_systems) {
      if (const auto found = by_name.find(name); found != by_name.end()) {
        add_edge(i, found->second);
      }
    }
    for (const auto& name : nodes[i].after_systems) {
      if (const auto found = by_name.find(name); found != by_name.end()) {
        add_edge(found->second, i);
      }
    }
    for (const auto set : nodes[i].before_sets) {
      if (const auto found = set_members.find(set); found != set_members.end()) {
        for (const auto other : found->second) {
          add_edge(i, other);
        }
      }
    }
    for (const auto set : nodes[i].after_sets) {
      if (const auto found = set_members.find(set); found != set_members.end()) {
        for (const auto other : found->second) {
          add_edge(other, i);
        }
      }
    }
  }

  // SystemSet configuration edges for this schedule.
  const auto sets_it = this->sets_.find(id);
  if (sets_it != this->sets_.end()) {
    for (const auto& [set, config] : sets_it->second) {
      const auto members = set_members.find(set);
      if (members == set_members.end()) {
        continue;
      }
      for (const auto other_set : config.before) {
        if (const auto others = set_members.find(other_set); others != set_members.end()) {
          for (const auto member : members->second) {
            for (const auto other : others->second) {
              add_edge(member, other);
            }
          }
        }
      }
      for (const auto other_set : config.after) {
        if (const auto others = set_members.find(other_set); others != set_members.end()) {
          for (const auto member : members->second) {
            for (const auto other : others->second) {
              add_edge(other, member);
            }
          }
        }
      }
    }
  }

  const auto reachable = [&](size_t from, size_t to) {
    std::vector<uint8_t> seen(count, 0);
    std::vector<size_t> stack { from };
    while (!stack.empty()) {
      const size_t current = stack.back();
      stack.pop_back();
      if (current == to) {
        return true;
      }
      if (seen[current]) {
        continue;
      }
      seen[current] = 1;
      for (const auto next : outgoing[current]) {
        stack.push_back(next);
      }
    }
    return false;
  };

  // Deterministic conflict edges in registration order, unless an explicit
  // path already orders the pair in the other direction.
  for (size_t i = 0; i < count; ++i) {
    for (size_t j = i + 1; j < count; ++j) {
      if (nodes[i].access.conflicts_with(nodes[j].access) && !reachable(j, i) && !reachable(i, j)) {
        add_edge(i, j);
      }
    }
  }

  std::vector<uint32_t> remaining = indegree;
  std::vector<size_t> ready;
  for (size_t i = 0; i < count; ++i) {
    if (remaining[i] == 0) {
      ready.push_back(i);
    }
  }
  std::sort(ready.begin(), ready.end());
  std::vector<std::vector<size_t>> levels;
  size_t visited = 0;
  while (!ready.empty()) {
    levels.push_back(ready);
    visited += ready.size();
    std::vector<size_t> next;
    for (const auto node : ready) {
      for (const auto successor : outgoing[node]) {
        if (--remaining[successor] == 0) {
          next.push_back(successor);
        }
      }
    }
    std::sort(next.begin(), next.end());
    ready = std::move(next);
  }
  if (visited != count) {
    return hierro::InvalidArgument("system dependency cycle detected");
  }
  compiled.levels = std::move(levels);
  compiled.valid = true;
  return hierro::Ok();
}

hierro::Status Schedule::compile() {
  if (this->compiled_) {
    return hierro::Ok();
  }
  for (auto& entry : this->schedules_) {
    HIERRO_RETURN_IF_ERROR(this->compile_schedule(entry.first));
  }
  this->compiled_ = true;
  return hierro::Ok();
}

bool Schedule::condition_passes(ScheduleId id, size_t node_index, const World& world) const {
  const auto storage_it = this->schedules_.find(id);
  if (storage_it == this->schedules_.end() || node_index >= storage_it->second.systems.size()) {
    return true;
  }
  const auto& node = storage_it->second.systems[node_index];
  for (const auto& condition : node.run_if) {
    if (condition && !condition(world)) {
      return false;
    }
  }
  const auto sets_it = this->sets_.find(id);
  if (sets_it == this->sets_.end()) {
    return true;
  }
  for (const auto set : node.sets) {
    const auto found = sets_it->second.find(set);
    if (found == sets_it->second.end()) {
      continue;
    }
    for (const auto& condition : found->second.run_if) {
      if (condition && !condition(world)) {
        return false;
      }
    }
  }
  return true;
}

hierro::Status Schedule::run_compiled(ScheduleId id, World& world) {
  const auto storage_it = this->schedules_.find(id);
  if (storage_it == this->schedules_.end()) {
    return hierro::Ok();
  }
  auto& compiled = storage_it->second.compiled;
  auto& nodes = storage_it->second.systems;
  if (!compiled.valid || nodes.empty()) {
    return hierro::Ok();
  }

  Commands pending(&world);
  std::mutex command_mutex;
  std::optional<hierro::Error> first_error;
  std::mutex error_mutex;
  const bool use_pool =
    this->parallel_ && this->task_pool_ != nullptr && this->task_pool_->worker_count() > 0;
  this->run_mask_.assign(std::max<size_t>(this->run_mask_.size(), nodes.size()), 0);

  for (const auto& level : compiled.levels) {
    if (level.empty()) {
      continue;
    }
    pending.flush(world);
    for (size_t i = 0; i < level.size(); ++i) {
      this->run_mask_[i] = this->condition_passes(id, level[i], world) ? 1u : 0u;
    }

    if (!use_pool) {
      for (size_t i = 0; i < level.size(); ++i) {
        if (this->run_mask_[i] == 0) {
          continue;
        }
        const size_t node_index = level[i];
        Commands local(&world);
        const auto status = nodes[node_index].call(world, local);
        pending.append(std::move(local));
        pending.flush(world);
        if (!status) {
          return status;
        }
      }
      continue;
    }

    std::atomic<uint32_t> remaining { 0 };
    for (size_t i = 0; i < level.size(); ++i) {
      const size_t node_index = level[i];
      if (
        this->run_mask_[i] == 0 || nodes[node_index].main_thread
        || nodes[node_index].access.exclusive
      ) {
        continue;
      }
      remaining.fetch_add(1, std::memory_order_relaxed);
      this->task_pool_->submit([&, node_index]() {
        Commands local(&world);
        const auto status = nodes[node_index].call(world, local);
        {
          std::lock_guard lock(command_mutex);
          pending.append(std::move(local));
        }
        if (!status) {
          std::lock_guard lock(error_mutex);
          if (!first_error) {
            first_error = status.error();
          }
        }
        remaining.fetch_sub(1, std::memory_order_release);
      });
    }

    // Main-thread systems wait for the parallel portion of this level. This
    // keeps direct registry access and Commands flushes deterministic.
    while (remaining.load(std::memory_order_acquire) != 0) {
      std::this_thread::yield();
    }
    for (size_t i = 0; i < level.size(); ++i) {
      const size_t node_index = level[i];
      if (
        this->run_mask_[i] == 0
        || (!nodes[node_index].main_thread && !nodes[node_index].access.exclusive)
      ) {
        continue;
      }
      pending.flush(world);
      Commands local(&world);
      const auto status = nodes[node_index].call(world, local);
      pending.append(std::move(local));
      pending.flush(world);
      if (!status) {
        std::lock_guard lock(error_mutex);
        if (!first_error) {
          first_error = status.error();
        }
      }
    }
    if (first_error) {
      return std::unexpected(*first_error);
    }
    pending.flush(world);
  }
  if (first_error) {
    return std::unexpected(*first_error);
  }
  return hierro::Ok();
}

hierro::Status Schedule::run_stage(Stage stage, World& world) {
  if (!valid_stage(stage)) {
    return hierro::InvalidArgument("Schedule::run_stage: invalid stage");
  }
  return this->run_schedule(stage_schedule_id(stage), world);
}

hierro::Status Schedule::run_schedule(ScheduleId id, World& world) {
  HIERRO_RETURN_IF_ERROR(this->compile());
  return this->run_compiled(id, world);
}

hierro::Status Schedule::run_frame(World& world) {
  HIERRO_RETURN_IF_ERROR(this->compile());
  for (const ScheduleId id : this->main_order_.schedules()) {
    if (id == stage_schedule_id(Stage::FixedUpdate)) {
      if (auto* time = world.try_resource<Time>()) {
        const float step = std::max(this->fixed_time_.step_seconds, 0.0001f);
        const uint32_t max_steps = std::max(this->fixed_time_.max_steps_per_frame, 1u);
        this->fixed_accumulator_ += double(std::max(time->delta_seconds, 0.f));
        uint32_t steps = 0;
        while (this->fixed_accumulator_ + 1e-7 >= double(step) && steps < max_steps) {
          const float original_delta = time->delta_seconds;
          time->delta_seconds = step;
          const auto status = this->run_stage(Stage::FixedUpdate, world);
          time->delta_seconds = original_delta;
          HIERRO_RETURN_IF_ERROR(status);
          this->fixed_accumulator_ -= double(step);
          ++steps;
        }
        if (this->fixed_accumulator_ >= double(step)) {
          // Drop excess accumulated time instead of entering a death spiral.
          this->fixed_accumulator_ = std::fmod(this->fixed_accumulator_, double(step));
        }
      }
      continue;
    }
    HIERRO_RETURN_IF_ERROR(this->run_compiled(id, world));
  }
  return hierro::Ok();
}

} // namespace hierro

namespace hierro {

SystemBuilder& SystemBuilder::named(std::string name) {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_).name = std::move(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::before_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_).before_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::after_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_).after_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::main_thread() {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_).main_thread = true;
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro
