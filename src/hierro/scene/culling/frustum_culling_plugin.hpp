#pragma once

#include "hierro/core/plugin.hpp"
#include <string_view>
#include <vector>

namespace hierro {

struct FrustumCullingSettings {
  bool enabled = true;
};

class FrustumCullingPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
