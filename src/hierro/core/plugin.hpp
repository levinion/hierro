#pragma once

#include "hierro/core/status.hpp"
#include <entt/core/type_info.hpp>
#include <optional>
#include <string_view>
#include <vector>

namespace hierro {

class App;

using PluginId = entt::id_type;

template<typename P>
constexpr PluginId plugin_id() {
  return entt::type_hash<P>::value();
}

class Plugin {
public:
  virtual ~Plugin() = default;
  virtual std::string_view name() const = 0;
  virtual hierro::Status build(App& app) = 0;

  // Strong dependency: the target must be registered and built first.
  virtual std::vector<PluginId> requires_plugins() const {
    return {};
  }

  // Soft ordering: build after the target only when it is registered.
  virtual std::vector<PluginId> after_plugins() const {
    return {};
  }

  // Soft slot ordering: build after the currently registered slot owner.
  virtual std::vector<std::string_view> after_slots() const {
    return {};
  }

  // Mutually exclusive slot (for example "shadow_provider").
  virtual std::optional<std::string_view> slot() const {
    return std::nullopt;
  }

  // A plugin group expands into child plugins during finish().
  virtual bool is_group() const {
    return false;
  }
};

} // namespace hierro
