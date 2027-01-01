#pragma once

#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/asset_server.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/spatial/time.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace hierro {

class PluginGroupBuilder;

class PluginGroup {
public:
  virtual ~PluginGroup() = default;
  virtual std::string_view name() const = 0;
  virtual PluginGroupBuilder build() const = 0;

  template<typename P, typename... Args>
  PluginGroupBuilder set(Args&&... args) const;
  template<typename P>
  PluginGroupBuilder disable() const;
  template<typename P>
  PluginGroupBuilder enable() const;
  template<typename P, typename... Args>
  PluginGroupBuilder add(Args&&... args) const;
  template<typename Old, typename New, typename... Args>
  PluginGroupBuilder replace(Args&&... args) const;
};

class PluginGroupBuilder {
public:
  PluginGroupBuilder() = default;
  PluginGroupBuilder(PluginGroupBuilder&&) noexcept = default;
  PluginGroupBuilder& operator=(PluginGroupBuilder&&) noexcept = default;
  PluginGroupBuilder(const PluginGroupBuilder&) = delete;
  PluginGroupBuilder& operator=(const PluginGroupBuilder&) = delete;

  template<typename P, typename... Args>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder& add(Args&&... args) & {
    this->replace_entry<P>(std::forward<Args>(args)...);
    return *this;
  }

  template<typename P, typename... Args>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder&& add(Args&&... args) && {
    this->add<P>(std::forward<Args>(args)...);
    return std::move(*this);
  }

  template<typename P, typename... Args>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder& set(Args&&... args) & {
    const auto id = plugin_id<P>();
    for (auto& entry : this->entries_) {
      if (entry.id == id) {
        const bool enabled = entry.enabled;
        entry.plugin = std::make_unique<P>(std::forward<Args>(args)...);
        entry.enabled = enabled;
        return *this;
      }
    }
    this->entries_.push_back(Entry { id, std::make_unique<P>(std::forward<Args>(args)...), true });
    return *this;
  }

  template<typename P, typename... Args>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder&& set(Args&&... args) && {
    this->set<P>(std::forward<Args>(args)...);
    return std::move(*this);
  }

  template<typename P>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder& disable() & {
    const auto id = plugin_id<P>();
    for (auto& entry : this->entries_) {
      if (entry.id == id) {
        entry.enabled = false;
        break;
      }
    }
    return *this;
  }

  template<typename P>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder&& disable() && {
    this->disable<P>();
    return std::move(*this);
  }

  template<typename P>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder& enable() & {
    const auto id = plugin_id<P>();
    for (auto& entry : this->entries_) {
      if (entry.id == id) {
        entry.enabled = true;
        break;
      }
    }
    return *this;
  }

  template<typename P>
    requires std::derived_from<P, Plugin>
  PluginGroupBuilder&& enable() && {
    this->enable<P>();
    return std::move(*this);
  }

  template<typename Old, typename New, typename... Args>
    requires std::derived_from<Old, Plugin> && std::derived_from<New, Plugin>
  PluginGroupBuilder& replace(Args&&... args) & {
    const auto old_id = plugin_id<Old>();
    const auto new_id = plugin_id<New>();
    size_t old_index = this->entries_.size();
    for (size_t i = 0; i < this->entries_.size(); ++i) {
      if (this->entries_[i].id == old_id) {
        old_index = i;
        break;
      }
    }
    if (old_index != this->entries_.size()) {
      for (size_t i = 0; i < this->entries_.size();) {
        if (i != old_index && this->entries_[i].id == new_id) {
          this->entries_.erase(this->entries_.begin() + static_cast<std::ptrdiff_t>(i));
          if (i < old_index) {
            --old_index;
          }
        } else {
          ++i;
        }
      }
      auto& entry = this->entries_[old_index];
      entry.id = new_id;
      entry.plugin = std::make_unique<New>(std::forward<Args>(args)...);
      entry.enabled = true;
      return *this;
    }
    return this->set<New>(std::forward<Args>(args)...);
  }

  template<typename Old, typename New, typename... Args>
    requires std::derived_from<Old, Plugin> && std::derived_from<New, Plugin>
  PluginGroupBuilder&& replace(Args&&... args) && {
    this->replace<Old, New>(std::forward<Args>(args)...);
    return std::move(*this);
  }

  template<typename P>
  bool contains() const {
    const auto id = plugin_id<P>();
    for (const auto& entry : this->entries_) {
      if (entry.id == id) {
        return true;
      }
    }
    return false;
  }

  template<typename P>
  bool is_enabled() const {
    const auto id = plugin_id<P>();
    for (const auto& entry : this->entries_) {
      if (entry.id == id) {
        return entry.enabled;
      }
    }
    return false;
  }

  hierro::Status finish(App& app);

private:
  struct Entry {
    PluginId id = 0;
    std::unique_ptr<Plugin> plugin;
    bool enabled = true;
  };

  template<typename P, typename... Args>
  void replace_entry(Args&&... args) {
    const auto id = plugin_id<P>();
    for (auto& entry : this->entries_) {
      if (entry.id == id) {
        entry.plugin = std::make_unique<P>(std::forward<Args>(args)...);
        entry.enabled = true;
        return;
      }
    }
    this->entries_.push_back(Entry { id, std::make_unique<P>(std::forward<Args>(args)...), true });
  }

  std::vector<Entry> entries_;
};

inline hierro::Status PluginGroupBuilder::finish(App& app) {
  for (auto& entry : this->entries_) {
    if (entry.enabled && entry.plugin) {
      app.add_plugin_instance(entry.id, std::move(entry.plugin));
    }
  }
  return hierro::Ok();
}

template<typename P, typename... Args>
PluginGroupBuilder PluginGroup::set(Args&&... args) const {
  auto builder = this->build();
  builder.set<P>(std::forward<Args>(args)...);
  return builder;
}

template<typename P>
PluginGroupBuilder PluginGroup::disable() const {
  auto builder = this->build();
  builder.disable<P>();
  return builder;
}

template<typename P>
PluginGroupBuilder PluginGroup::enable() const {
  auto builder = this->build();
  builder.enable<P>();
  return builder;
}

template<typename P, typename... Args>
PluginGroupBuilder PluginGroup::add(Args&&... args) const {
  auto builder = this->build();
  builder.add<P>(std::forward<Args>(args)...);
  return builder;
}

template<typename Old, typename New, typename... Args>
PluginGroupBuilder PluginGroup::replace(Args&&... args) const {
  auto builder = this->build();
  builder.replace<Old, New>(std::forward<Args>(args)...);
  return builder;
}

class MinimalPlugins final: public PluginGroup {
public:
  std::string_view name() const override {
    return "minimal_plugins";
  }

  PluginGroupBuilder build() const override {
    PluginGroupBuilder builder;
    builder.add<LogPlugin>().add<TimePlugin>().add<InputPlugin>().add<AssetPlugin>();
    return builder;
  }
};

} // namespace hierro
