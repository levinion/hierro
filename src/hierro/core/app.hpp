#pragma once

#include "hierro/core/events.hpp"
#include "hierro/core/plugin.hpp"
#include "hierro/core/schedule.hpp"
#include "hierro/core/world.hpp"
#include "hierro/core/status.hpp"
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
    if (this->world_.has_resource<Events<T>>()) {
      return *this;
    }
    this->world_.insert_resource<Events<T>>();
    this->schedule_.add_system(Stage::First, [](World& world) -> hierro::Status {
      if (auto* events = world.try_resource<Events<T>>()) {
        events->update();
      }
      return hierro::Ok();
    });
    return *this;
  }

  App& add_system(Stage stage, SystemFn fn) {
    this->schedule_.add_system(stage, std::move(fn));
    return *this;
  }

  template<typename F>
    requires(!std::is_same_v<std::decay_t<F>, SystemFn>) && std::is_invocable_v<F&, World&>
  App& add_system(Stage stage, F&& fn) {
    this->schedule_.add_system(stage, std::forward<F>(fn));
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

  // Expands groups, validates dependencies/slots, topologically orders plugins,
  // and builds them exactly once. Idempotent.
  hierro::Status finish();

  hierro::Status update();
  hierro::Status run();
  bool should_exit() const;

private:
  struct PendingPlugin {
    PluginId id = 0;
    std::unique_ptr<Plugin> plugin;
    bool expanded = false;
  };

  World world_;
  Schedule schedule_;
  std::vector<PendingPlugin> plugins_;
  std::unordered_set<PluginId> plugin_hashes_;
  std::optional<hierro::Error> init_error_;
  bool started_ = false;
  bool finished_ = false;
  bool building_ = false;
};

} // namespace hierro
