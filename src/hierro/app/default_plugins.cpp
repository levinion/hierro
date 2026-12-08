#include "hierro/app/default_plugins.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#ifdef HIERRO_AUDIO
  #include "hierro/audio/audio_plugin.hpp"
#endif
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/shader_hot_reload_plugin.hpp"
#include "hierro/scene/pbr_plugin.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#ifdef HIERRO_DEBUG_UI
  #include "hierro/debug/debug_plugins.hpp"
#endif

namespace hierro {

PluginGroupBuilder DefaultPlugins::build() const {
  PluginGroupBuilder builder;
  builder.add<LogPlugin>()
    .add<TimePlugin>()
    .add<InputPlugin>()
    .add<AssetPlugin>()
#ifdef HIERRO_AUDIO
    .add<AudioPlugin>()
#endif
    .add<WindowPlugin>()
    .add<RenderPlugin>()
    .add<ShaderHotReloadPlugin>()
    .add<PbrPlugin>()
    .add<UiRenderPlugin>();
#ifdef HIERRO_DEBUG_UI
  add_debug_plugins(builder);
#endif
  return builder;
}

} // namespace hierro
