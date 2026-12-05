#include "hierro/debug/debug_plugins.hpp"
#include "hierro/debug/debug_overlay_plugin.hpp"

namespace hierro {

void add_debug_plugins(PluginGroupBuilder& builder) {
  builder.add<DebugOverlayPlugin>();
}

} // namespace hierro
