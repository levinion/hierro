#include "hierro/debug/debug_plugins.hpp"
#include "hierro/debug/debug_overlay_plugin.hpp"
#include "hierro/debug/imgui_plugin.hpp"

namespace hierro {

void add_debug_plugins(PluginGroupBuilder& builder) {
  builder.add<ImGuiPlugin>().add<DebugOverlayPlugin>();
}

} // namespace hierro
