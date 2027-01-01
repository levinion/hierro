#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <string_view>

namespace hierro {

// Scene-level billboard orientation pass. Kept outside core because it depends
// on Camera and Billboard, while Transform propagation itself is shared.
class BillboardPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
