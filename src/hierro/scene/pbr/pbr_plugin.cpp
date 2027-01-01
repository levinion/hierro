#include "hierro/scene/pbr/pbr_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/scene/effects/billboard_plugin.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/culling/occlusion_culling_plugin.hpp"
#include "hierro/scene/effects/effects_3d.hpp"
#include "hierro/scene/effects/gizmos_3d_plugin.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/scene/pbr/skybox_plugin.hpp"
#include "hierro/scene/pbr/transparent_pbr_plugin.hpp"
#include "hierro/scene/picking/picking_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/spatial/transform_plugin.hpp"
#include <algorithm>

namespace hierro {

PluginGroupBuilder PbrPlugin::build_group(const PbrConfig& config) {
  PluginGroupBuilder builder;
  builder.add<ScenePlugin>()
    .add<TransformPlugin>()
    .add<BillboardPlugin>()
    .add<AnimationPlugin>()
    .add<PickingPlugin>();

  const bool ray_trace = config.renderer == MainRendererMode::RayTrace;
  const bool deferred =
    config.renderer == MainRendererMode::Deferred && config.msaa == SampleCount::e1;
  const bool forward = !ray_trace && !deferred;
  const bool screen_space = !ray_trace && config.msaa == SampleCount::e1;

  if (forward) {
    ForwardPbrConfig pbr;
    pbr.samples = config.msaa;
    builder.add<ForwardPbrPlugin>(pbr);
  } else if (deferred) {
    builder.add<DeferredPbrPlugin>();
  } else {
    builder.add<RayTracingScenePlugin>().add<RayTracePbrPlugin>();
  }

  if (!ray_trace && config.shadows) {
    CascadedShadowConfig shadows;
    shadows.cascade_count = std::clamp(config.shadow_cascades, 1u, 4u);
    builder.add<CascadedShadowPlugin>(shadows);
  }

  if (!ray_trace) {
    builder.add<FrustumCullingPlugin>();
    builder.add<ClusteredLightPlugin>();
    builder.add<TransparentPbrPlugin>();
    builder.add<SkyboxPlugin>();
    builder.add<Gizmos3dPlugin>();
  }
  builder.add<Effects3dPlugin>();
  builder.add<PostProcessPlugin>();

  const bool screen_space_effects = screen_space && !ray_trace;
  if (screen_space_effects) {
    builder.add<TaaPlugin>().add<SsrPlugin>().add<SsgiPlugin>();
    if (deferred) {
      builder.add<GtaoPlugin>().add<ContactShadowsPlugin>();
    }
  }
  const bool need_hiz =
    screen_space_effects || (screen_space && config.occlusion == OcclusionCullingMode::HiZ);
  if (need_hiz && !builder.contains<HiZPlugin>()) {
    builder.add<HiZPlugin>();
  }

  if (!ray_trace) {
    if (config.occlusion == OcclusionCullingMode::None) {
      // Hardware query culling is the default; nothing to add.
    } else if (config.occlusion == OcclusionCullingMode::HiZ && screen_space) {
      builder.add<HiZCullingPlugin>();
    } else {
      builder.add<OcclusionCullingPlugin>();
    }
  }

  if (config.rt_fallback && screen_space && !ray_trace) {
    if (!builder.contains<RayTracingScenePlugin>()) {
      builder.add<RayTracingScenePlugin>();
    }
    if (builder.contains<SsrPlugin>()) {
      builder.add<SsrRtFallbackPlugin>();
    }
    if (builder.contains<SsgiPlugin>()) {
      builder.add<SsgiRtFallbackPlugin>();
    }
  }
  return builder;
}

hierro::Status PbrPlugin::build(App& app) {
  return PbrPlugin::build_group(this->config_).finish(app);
}

} // namespace hierro
