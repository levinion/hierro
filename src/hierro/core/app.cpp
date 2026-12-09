#include "hierro/core/app.hpp"
#include "hierro/core/plugin_group.hpp"
#include <algorithm>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hierro {

App::App() {
  this->schedule_.set_task_pool(&this->task_pool_);
  this->schedule_.set_parallel(true);
  this->add_event<AppExit>();
}

App::~App() = default;

App& App::add_plugin_instance(PluginId id, std::unique_ptr<Plugin> plugin) {
  if (this->finished_ || this->building_) {
    if (!this->init_error_) {
      this->init_error_ = hierro::Error {
        hierro::Code::FailedPrecondition,
        "cannot add a plugin after finish or during plugin construction",
      };
    }
    return *this;
  }
  if (!plugin || !this->plugin_hashes_.insert(id).second) {
    if (!this->init_error_) {
      this->init_error_ =
        hierro::Error { hierro::Code::InvalidArgument, "plugin already registered" };
    }
    return *this;
  }
  this->plugins_.push_back(PendingPlugin { id, std::move(plugin) });
  return *this;
}

App& App::add_plugins(PluginGroupBuilder&& builder) {
  if (auto status = builder.finish(*this); !status) {
    if (!this->init_error_) {
      this->init_error_ = status.error();
    }
  }
  return *this;
}

hierro::Status App::finish() {
  if (this->finished_) {
    if (this->init_error_) {
      return std::unexpected(*this->init_error_);
    }
    return hierro::Ok();
  }
  if (this->init_error_) {
    this->finished_ = true;
    return std::unexpected(*this->init_error_);
  }

  const auto fail = [this](hierro::Error error) -> hierro::Status {
    this->init_error_ = std::move(error);
    this->finished_ = true;
    return std::unexpected(*this->init_error_);
  };

  // Groups may append more plugins (including more groups) while expanding.
  for (size_t i = 0; i < this->plugins_.size(); ++i) {
    PendingPlugin* entry = &this->plugins_[i];
    if (entry->expanded || !entry->plugin || !entry->plugin->is_group()) {
      continue;
    }
    entry->expanded = true;
    Plugin* group = entry->plugin.get();
    const auto status = group->build(*this);
    if (!status) {
      return fail(status.error());
    }
    if (this->init_error_) {
      return fail(*this->init_error_);
    }
  }

  std::vector<size_t> concrete;
  concrete.reserve(this->plugins_.size());
  for (size_t i = 0; i < this->plugins_.size(); ++i) {
    if (this->plugins_[i].plugin && !this->plugins_[i].plugin->is_group()) {
      concrete.push_back(i);
    }
  }
  if (concrete.empty()) {
    const auto compile_status = this->schedule_.compile();
    if (!compile_status) {
      return fail(compile_status.error());
    }
    this->finished_ = true;
    return hierro::Ok();
  }

  // Slot exclusivity.
  std::unordered_map<std::string, size_t> slot_owners;
  for (size_t i = 0; i < concrete.size(); ++i) {
    const auto slot = this->plugins_[concrete[i]].plugin->slot();
    if (!slot || slot->empty()) {
      continue;
    }
    const std::string slot_name(*slot);
    const auto [it, inserted] = slot_owners.emplace(slot_name, i);
    if (!inserted) {
      const auto& first = *this->plugins_[concrete[it->second]].plugin;
      const auto& second = *this->plugins_[concrete[i]].plugin;
      return fail(
        hierro::Error {
          hierro::Code::InvalidArgument,
          "plugin slot '" + slot_name + "' is occupied by '" + std::string(first.name()) + "' and '"
            + std::string(second.name()) + "'",
        }
      );
    }
  }

  std::unordered_set<PluginId> concrete_ids;
  concrete_ids.reserve(concrete.size());
  std::unordered_map<PluginId, size_t> index_by_id;
  index_by_id.reserve(concrete.size());
  for (size_t i = 0; i < concrete.size(); ++i) {
    const auto id = this->plugins_[concrete[i]].id;
    concrete_ids.insert(id);
    index_by_id.emplace(id, i);
  }

  // Strong dependencies must name a registered concrete plugin.
  for (size_t i = 0; i < concrete.size(); ++i) {
    const auto& plugin = *this->plugins_[concrete[i]].plugin;
    for (const auto dependency : plugin.requires_plugins()) {
      if (!concrete_ids.contains(dependency)) {
        return fail(
          hierro::Error {
            hierro::Code::FailedPrecondition,
            "plugin '" + std::string(plugin.name()) + "' requires an unregistered plugin",
          }
        );
      }
    }
  }

  std::vector<std::unordered_set<size_t>> outgoing(concrete.size());
  std::vector<size_t> indegree(concrete.size(), 0);
  const auto add_edge = [&](size_t from, size_t to) {
    if (from == to) {
      return;
    }
    if (outgoing[from].insert(to).second) {
      ++indegree[to];
    }
  };
  for (size_t i = 0; i < concrete.size(); ++i) {
    const auto& plugin = *this->plugins_[concrete[i]].plugin;
    for (const auto dependency : plugin.requires_plugins()) {
      const auto found = index_by_id.find(dependency);
      if (found != index_by_id.end()) {
        add_edge(found->second, i);
      }
    }
    for (const auto dependency : plugin.after_plugins()) {
      const auto found = index_by_id.find(dependency);
      if (found != index_by_id.end()) {
        add_edge(found->second, i);
      }
    }
    for (const auto slot : plugin.after_slots()) {
      const auto found = slot_owners.find(std::string(slot));
      if (found != slot_owners.end()) {
        add_edge(found->second, i);
      }
    }
  }

  // Stable Kahn ordering: registration index breaks ties.
  std::set<size_t> ready;
  for (size_t i = 0; i < concrete.size(); ++i) {
    if (indegree[i] == 0) {
      ready.insert(i);
    }
  }
  std::vector<size_t> order;
  order.reserve(concrete.size());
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
  if (order.size() != concrete.size()) {
    return fail(
      hierro::Error {
        hierro::Code::InvalidArgument,
        "plugin dependency cycle detected",
      }
    );
  }

  this->building_ = true;
  for (const auto index : order) {
    auto* plugin = this->plugins_[concrete[index]].plugin.get();
    const auto status = plugin->build(*this);
    if (!status) {
      this->building_ = false;
      return fail(status.error());
    }
    if (this->init_error_) {
      this->building_ = false;
      return fail(*this->init_error_);
    }
  }
  this->building_ = false;
  const auto compile_status = this->schedule_.compile();
  if (!compile_status) {
    return fail(compile_status.error());
  }
  this->finished_ = true;
  return hierro::Ok();
}

hierro::Status App::update() {
  HIERRO_RETURN_IF_ERROR(this->finish());
  if (this->started_) {
    return this->schedule_.run_frame(this->world_);
  }
  HIERRO_RETURN_IF_ERROR(this->schedule_.run_stage(Stage::Startup, this->world_));
  this->started_ = true;
  return this->schedule_.run_frame(this->world_);
}

hierro::Status App::run() {
  HIERRO_RETURN_IF_ERROR(this->finish());
  if (this->runner_) {
    const auto runner_status = this->runner_(*this);
    const auto shutdown_status = this->shutdown();
    if (!runner_status) {
      return runner_status;
    }
    return shutdown_status;
  }
  while (true) {
    if (auto status = this->update(); !status) {
      (void)this->shutdown();
      return status;
    }
    if (this->should_exit()) {
      break;
    }
  }
  return this->shutdown();
}

hierro::Status App::shutdown() {
  if (this->shutdown_) {
    return hierro::Ok();
  }
  HIERRO_RETURN_IF_ERROR(this->finish());
  // Mark before running the schedule so a failing shutdown system cannot run
  // twice.
  this->shutdown_ = true;
  return this->schedule_.run_stage(Stage::Shutdown, this->world_);
}

bool App::should_exit() const {
  const auto* events = this->world_.try_resource<Events<AppExit>>();
  return events && !events->empty();
}

} // namespace hierro
