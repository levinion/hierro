#include "hierro/core/schedule.hpp"
#include "hierro/core/time.hpp"
#include <algorithm>
#include <cmath>
#include <set>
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
  const auto sets_it = this->sets_.find(id);
  if (storage_it == this->schedules_.end() && sets_it == this->sets_.end()) {
    return hierro::Ok();
  }

  auto* nodes = storage_it != this->schedules_.end() ? &storage_it->second.systems : nullptr;
  auto* compiled = storage_it != this->schedules_.end() ? &storage_it->second.compiled : nullptr;
  const size_t count = nodes ? nodes->size() : 0;

  std::unordered_map<SystemSetId, std::vector<SystemSetId>> set_parents;
  if (sets_it != this->sets_.end()) {
    for (const auto& [set, config] : sets_it->second) {
      if (!config.parent_sets.empty()) {
        set_parents[set] = config.parent_sets;
      }
    }
  }

  std::unordered_map<SystemSetId, uint8_t> visit_state;
  const auto visit_set = [&](auto&& self, SystemSetId set) -> bool {
    auto& state = visit_state[set];
    if (state == 1) {
      return false;
    }
    if (state == 2) {
      return true;
    }
    state = 1;
    if (const auto found = set_parents.find(set); found != set_parents.end()) {
      for (const auto parent : found->second) {
        if (!self(self, parent)) {
          return false;
        }
      }
    }
    state = 2;
    return true;
  };
  if (sets_it != this->sets_.end()) {
    for (const auto& [set, config] : sets_it->second) {
      if (!visit_set(visit_set, set)) {
        return hierro::InvalidArgument("system set hierarchy cycle detected");
      }
    }
  }

  const auto collect_set_closure =
    [&](const std::vector<SystemSetId>& direct_sets) -> std::vector<SystemSetId> {
    std::vector<SystemSetId> effective;
    std::unordered_set<SystemSetId> seen;
    std::vector<SystemSetId> stack;
    for (const auto set : direct_sets) {
      stack.push_back(set);
    }
    while (!stack.empty()) {
      const auto set = stack.back();
      stack.pop_back();
      if (!seen.insert(set).second) {
        continue;
      }
      effective.push_back(set);
      if (const auto found = set_parents.find(set); found != set_parents.end()) {
        for (const auto parent : found->second) {
          stack.push_back(parent);
        }
      }
    }
    return effective;
  };

  std::vector<std::vector<SystemSetId>> effective_sets(count);
  std::unordered_map<SystemSetId, std::vector<size_t>> set_members;
  for (size_t i = 0; i < count; ++i) {
    effective_sets[i] = collect_set_closure((*nodes)[i].sets);
    for (const auto set : effective_sets[i]) {
      set_members[set].push_back(i);
    }
  }

  std::vector<std::unordered_set<size_t>> outgoing(count);
  std::vector<size_t> indegree(count, 0);
  const auto add_edge = [&](size_t from, size_t to) {
    if (from == to) {
      return;
    }
    if (outgoing[from].insert(to).second) {
      ++indegree[to];
    }
  };

  for (size_t i = 0; i < count; ++i) {
    const auto& node = (*nodes)[i];
    for (const auto target : node.before_nodes) {
      if (target < count) {
        add_edge(i, target);
      }
    }
    for (const auto target : node.after_nodes) {
      if (target < count) {
        add_edge(target, i);
      }
    }
    for (const auto set : node.before_sets) {
      if (const auto found = set_members.find(set); found != set_members.end()) {
        for (const auto other : found->second) {
          add_edge(i, other);
        }
      }
    }
    for (const auto set : node.after_sets) {
      if (const auto found = set_members.find(set); found != set_members.end()) {
        for (const auto other : found->second) {
          add_edge(other, i);
        }
      }
    }
  }

  // SystemSet configuration edges for this schedule.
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

  // Deterministic Kahn ordering: registration index breaks ties so unconstrained
  // systems execute in exact registration order.
  std::set<size_t> ready;
  for (size_t i = 0; i < count; ++i) {
    if (indegree[i] == 0) {
      ready.insert(i);
    }
  }
  std::vector<size_t> order;
  order.reserve(count);
  while (!ready.empty()) {
    const size_t current = *ready.begin();
    ready.erase(ready.begin());
    order.push_back(current);
    for (const auto next : outgoing[current]) {
      if (--indegree[next] == 0) {
        ready.insert(next);
      }
    }
  }
  if (order.size() != count) {
    return hierro::InvalidArgument("system dependency cycle detected");
  }
  if (compiled) {
    compiled->order = std::move(order);
    compiled->effective_sets = std::move(effective_sets);
    compiled->valid = true;
  }
  return hierro::Ok();
}

hierro::Status Schedule::compile() {
  if (this->compiled_) {
    return hierro::Ok();
  }
  std::vector<ScheduleId> schedule_ids;
  schedule_ids.reserve(this->schedules_.size() + this->sets_.size());
  for (const auto& [id, storage] : this->schedules_) {
    schedule_ids.push_back(id);
  }
  for (const auto& [id, sets] : this->sets_) {
    if (!this->schedules_.contains(id)) {
      schedule_ids.push_back(id);
    }
  }
  for (const auto id : schedule_ids) {
    HIERRO_RETURN_IF_ERROR(this->compile_schedule(id));
  }
  this->compiled_ = true;
  return hierro::Ok();
}

bool Schedule::condition_passes(ScheduleId id, size_t node_index, const World& world) const {
  const auto storage_it = this->schedules_.find(id);
  if (storage_it == this->schedules_.end() || node_index >= storage_it->second.systems.size()) {
    return true;
  }
  const auto& storage = storage_it->second;
  const auto& node = storage.systems[node_index];
  for (const auto& condition : node.run_if) {
    if (condition && !condition(world)) {
      return false;
    }
  }
  const auto sets_it = this->sets_.find(id);
  if (sets_it == this->sets_.end()) {
    return true;
  }
  if (node_index >= storage.compiled.effective_sets.size()) {
    return true;
  }
  for (const auto set : storage.compiled.effective_sets[node_index]) {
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
  auto& storage = storage_it->second;
  auto& compiled = storage.compiled;
  auto& nodes = storage.systems;
  if (!compiled.valid || nodes.empty()) {
    return hierro::Ok();
  }

  for (const size_t node_index : compiled.order) {
    if (node_index >= nodes.size()) {
      continue;
    }
    if (!this->condition_passes(id, node_index, world)) {
      continue;
    }
    world.advance_change_tick();
    Commands local(&world);
    const auto status = nodes[node_index].call(world, local);
    local.flush(world);
    if (!status) {
      return status;
    }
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
  const auto status = this->run_compiled(id, world);
  world.advance_change_tick();
  return status;
}

hierro::Status Schedule::run_frame(World& world) {
  HIERRO_RETURN_IF_ERROR(this->compile());
  world.begin_frame_change_tracking();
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
  world.advance_change_tick();
  return hierro::Ok();
}

} // namespace hierro

namespace hierro {

SystemId SystemBuilder::id() const {
  if (!this->schedule_) {
    return {};
  }
  return SystemId { this->schedule_id_, static_cast<uint32_t>(this->index_) };
}

SystemBuilder& SystemBuilder::named(std::string name) {
  if (this->schedule_) {
    this->schedule_->node(this->schedule_id_, this->index_).name = std::move(name);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::before(SystemId other) {
  if (this->schedule_ && other.valid() && other.schedule == this->schedule_id_) {
    this->schedule_->node(this->schedule_id_, this->index_).before_nodes.push_back(other.index);
    this->schedule_->invalidate();
  }
  return *this;
}

SystemBuilder& SystemBuilder::after(SystemId other) {
  if (this->schedule_ && other.valid() && other.schedule == this->schedule_id_) {
    this->schedule_->node(this->schedule_id_, this->index_).after_nodes.push_back(other.index);
    this->schedule_->invalidate();
  }
  return *this;
}

} // namespace hierro
