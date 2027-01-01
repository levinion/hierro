#include "hierro/core/ecs/app.hpp"
#include "hierro/core/ecs/plugin_group.hpp"
#include "hierro/core/base/topo_sort.hpp"
#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hierro {
namespace {
  template<typename PendingPlugins>
  hierro::Status expand_plugin_groups(
    App& app,
    PendingPlugins& plugins,
    const std::optional<hierro::Error>& init_error
  ) {
    // Groups may append more plugins (including more groups) while expanding.
    for (size_t i = 0; i < plugins.size(); ++i) {
      auto* entry = &plugins[i];
      if (entry->expanded || !entry->plugin || !entry->plugin->is_group()) {
        continue;
      }
      entry->expanded = true;
      auto* group = entry->plugin.get();
      const auto status = group->build(app);
      if (!status) {
        return status;
      }
      if (init_error) {
        return std::unexpected(*init_error);
      }
    }
    return hierro::Ok();
  }

  template<typename PendingPlugins>
  std::vector<size_t> collect_concrete_plugins(const PendingPlugins& plugins) {
    std::vector<size_t> concrete;
    concrete.reserve(plugins.size());
    for (size_t i = 0; i < plugins.size(); ++i) {
      if (plugins[i].plugin && !plugins[i].plugin->is_group()) {
        concrete.push_back(i);
      }
    }
    return concrete;
  }

  template<typename PendingPlugins>
  hierro::StatusOr<std::vector<size_t>> plan_plugin_build_order(
    const PendingPlugins& plugins,
    const std::vector<size_t>& concrete
  ) {
    std::unordered_set<PluginId> concrete_ids;
    concrete_ids.reserve(concrete.size());
    std::unordered_map<PluginId, size_t> index_by_id;
    index_by_id.reserve(concrete.size());
    for (size_t i = 0; i < concrete.size(); ++i) {
      const auto id = plugins[concrete[i]].id;
      concrete_ids.insert(id);
      index_by_id.emplace(id, i);
    }

    // Strong dependencies must name a registered concrete plugin.
    for (size_t i = 0; i < concrete.size(); ++i) {
      const auto& plugin = *plugins[concrete[i]].plugin;
      for (const auto dependency : plugin.requires_plugins()) {
        if (!concrete_ids.contains(dependency)) {
          return std::unexpected(hierro::Error {
            hierro::Code::FailedPrecondition,
            "plugin '" + std::string(plugin.name()) + "' requires an unregistered plugin",
          });
        }
      }
    }

    DirectedGraph graph(concrete.size());
    for (size_t i = 0; i < concrete.size(); ++i) {
      const auto& plugin = *plugins[concrete[i]].plugin;
      for (const auto dependency : plugin.requires_plugins()) {
        const auto found = index_by_id.find(dependency);
        if (found != index_by_id.end()) {
          graph.add_edge(found->second, i);
        }
      }
      for (const auto dependency : plugin.after_plugins()) {
        const auto found = index_by_id.find(dependency);
        if (found != index_by_id.end()) {
          graph.add_edge(found->second, i);
        }
      }
      for (const auto dependency : plugin.before_plugins()) {
        const auto found = index_by_id.find(dependency);
        if (found != index_by_id.end()) {
          graph.add_edge(i, found->second);
        }
      }
    }

    // Stable Kahn ordering: registration index breaks ties.
    auto order = deterministic_topo_sort(concrete.size(), graph.outgoing, graph.indegree);
    if (!order) {
      return std::unexpected(hierro::Error {
        hierro::Code::InvalidArgument,
        "plugin dependency cycle detected",
      });
    }
    return std::move(*order);
  }

  template<typename PendingPlugins, typename Phase>
  hierro::Status run_plugin_phase(
    PendingPlugins& plugins,
    const std::vector<size_t>& concrete,
    const std::vector<size_t>& order,
    const std::optional<hierro::Error>& init_error,
    Phase&& phase
  ) {
    for (const auto index : order) {
      auto* plugin = plugins[concrete[index]].plugin.get();
      const auto status = phase(*plugin);
      if (!status) {
        return status;
      }
      if (init_error) {
        return std::unexpected(*init_error);
      }
    }
    return hierro::Ok();
  }
} // namespace

App::App() {
  this->add_event<AppExit>();
}

App::~App() {
  if (this->finished_ && !this->shutdown_) {
    (void)this->shutdown();
  }
}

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

  const auto expand_status = expand_plugin_groups(*this, this->plugins_, this->init_error_);
  if (!expand_status) {
    return fail(expand_status.error());
  }

  const auto concrete = collect_concrete_plugins(this->plugins_);
  if (concrete.empty()) {
    const auto compile_status = this->schedule_.compile();
    if (!compile_status) {
      return fail(compile_status.error());
    }
    this->finished_ = true;
    return hierro::Ok();
  }

  auto order = plan_plugin_build_order(this->plugins_, concrete);
  if (!order) {
    return fail(order.error());
  }

  this->building_ = true;
  const auto build_status = run_plugin_phase(
    this->plugins_,
    concrete,
    *order,
    this->init_error_,
    [this](Plugin& plugin) { return plugin.build(*this); }
  );
  if (!build_status) {
    this->building_ = false;
    return fail(build_status.error());
  }
  const auto finish_status = run_plugin_phase(
    this->plugins_,
    concrete,
    *order,
    this->init_error_,
    [this](Plugin& plugin) { return plugin.finish(*this); }
  );
  this->building_ = false;
  if (!finish_status) {
    return fail(finish_status.error());
  }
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
