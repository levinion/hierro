#include "hierro/scene/default_plugins.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/async_asset_plugin.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/culling/occlusion_culling_plugin.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include "hierro/scene/pbr/clustered_light_plugin.hpp"
#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/scene/pbr/skybox_plugin.hpp"
#include "hierro/scene/pbr/transparent_pbr_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/shader_hot_reload_plugin.hpp"
#include "hierro/window/window_plugin.hpp"

namespace hierro {

PluginGroupBuilder DefaultPlugins::build_default() {
  PluginGroupBuilder builder;
  builder.add<TimePlugin>()
    .add<InputPlugin>()
    .add<AssetPlugin>()
    .add<WindowPlugin>()
    .add<RenderPlugin>()
    .add<ShaderHotReloadPlugin>()
    .add<ScenePlugin>()
    .add<TransformPlugin>()
    .add<AsyncAssetPlugin>()
    .add<CascadedShadowPlugin>()
    .add<FrustumCullingPlugin>()
    .add<OcclusionCullingPlugin>()
    .add<ForwardPbrPlugin>()
    .add<ClusteredLightPlugin>()
    .add<TransparentPbrPlugin>()
    .add<SkyboxPlugin>()
    .add<PostProcessPlugin>();
  return builder;
}

} // namespace hierro
