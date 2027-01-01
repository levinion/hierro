#pragma once

#include "hierro/core/ecs/plugin_group.hpp"

namespace hierro {

// Registers the optional debug UI plugins without exposing their concrete
// implementation headers to the app assembly layer.
void add_debug_plugins(PluginGroupBuilder& builder);

} // namespace hierro
