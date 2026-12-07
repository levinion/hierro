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

Schedule::SystemNode& Schedule::node(Stage stage, size_t index) {
  return this->systems_[static_cast<size_t>(stage)][index];
}

const Schedule::SystemNode& Schedule::node(Stage stage, size_t index) const {
  return this->systems_[static_cast<size_t>(stage)][index];
}

void Schedule::invalidate() {
  this->compiled_ = false;
  for (auto& stage : this->compiled_stages_) {
    stage = {};
  }
}

hierro::Status Schedule::compile_stage(size_t stage_index) {
  auto& nodes = this->systems_[stage_index];
  auto& compiled = this->compiled_stages_[stage_index];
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

  // SystemSet configuration edges.
  for (const auto& [set, config] : this->sets_) {
    if (static_cast<size_t>(config.stage) != stage_index) {
      continue;
    }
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
  for (size_t i = 0; i < kStageCount; ++i) {
    RETURN_IF_ERROR(this->compile_stage(i));
  }
  this->compiled_ = true;
  return hierro::Ok();
}

bool Schedule::condition_passes(size_t stage_index, size_t node_index, const World& world) const {
  const auto& node = this->systems_[stage_index][node_index];
  for (const auto& condition : node.run_if) {
    if (condition && !condition(world)) {
      return false;
    }
  }
  for (const auto set : node.sets) {
    const auto found = this->sets_.find(set);
    if (found == this->sets_.end()) {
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

hierro::Status Schedule::run_compiled(size_t stage_index, World& world) {
  auto& compiled = this->compiled_stages_[stage_index];
  auto& nodes = this->systems_[stage_index];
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
      this->run_mask_[i] = this->condition_passes(stage_index, level[i], world) ? 1u : 0u;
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
  RETURN_IF_ERROR(this->compile());
  return this->run_compiled(static_cast<size_t>(stage), world);
}

hierro::Status Schedule::run_frame(World& world) {
  RETURN_IF_ERROR(this->run_stage(Stage::First, world));
  RETURN_IF_ERROR(this->run_stage(Stage::PreUpdate, world));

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
      RETURN_IF_ERROR(status);
      this->fixed_accumulator_ -= double(step);
      ++steps;
    }
    if (this->fixed_accumulator_ >= double(step)) {
      // Drop excess accumulated time instead of entering a death spiral.
      this->fixed_accumulator_ = std::fmod(this->fixed_accumulator_, double(step));
    }
  }

  constexpr Stage stages[] = {
    Stage::Update,        Stage::PostUpdate, Stage::TransformPropagate,
    Stage::RenderExtract, Stage::Render,     Stage::Last,
  };
  for (const auto stage : stages) {
    RETURN_IF_ERROR(this->run_stage(stage, world));
  }
  return hierro::Ok();
}

} // namespace hierro

namespace hierro {

SystemBuilder& SystemBuilder::named(std::string name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).name = std::move(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::before_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).before_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::after_system(std::string_view name) {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).after_systems.emplace_back(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::main_thread() {
  if (this->schedule_) {
    this->schedule_->node(this->stage_, this->index_).main_thread = true;
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro
