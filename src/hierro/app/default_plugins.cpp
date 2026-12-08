#include "hierro/app/default_plugins.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/core/log.hpp"
#ifdef HIERRO_AUDIO
  #include "hierro/audio/audio_plugin.hpp"
#endif
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/shader_hot_reload_plugin.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/culling/occlusion_culling_plugin.hpp"
#include "hierro/scene/effects/effects_3d.hpp"
#include "hierro/scene/gizmos_3d_plugin.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include "hierro/scene/pbr/clustered_light_plugin.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/scene/pbr/skybox_plugin.hpp"
#include "hierro/scene/pbr/transparent_pbr_plugin.hpp"
#include "hierro/scene/picking/picking_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/sss_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#ifdef HIERRO_DEBUG_UI
  #include "hierro/debug/debug_plugins.hpp"
#endif
#include <algorithm>

namespace hierro {

PluginGroupBuilder DefaultPluginsConfig::build() const {
  auto builder = DefaultPlugins::build_default();
  builder.set<LogPlugin>(this->log_config_);
  auto renderer = this->renderer_;
  auto aa = this->aa_;
  const bool rt = renderer == MainRendererMode::RayTrace;
  if (renderer == MainRendererMode::Deferred && aa == AntiAliasingMode::Msaa4x) {
    renderer = MainRendererMode::Forward;
  }
  if (aa == AntiAliasingMode::Taa && (!this->post_process_ || rt)) {
    aa = AntiAliasingMode::None;
  }

  if (this->windowed_) {
    builder.set<WindowPlugin>(this->window_config_);
  } else {
    builder.disable<WindowPlugin>();
  }
  builder.set<RenderPlugin>(this->render_config_);

  if (!this->shadows_ || rt) {
    builder.disable<CascadedShadowPlugin>();
  } else {
    CascadedShadowConfig shadows;
    shadows.cascade_count = std::clamp(this->shadow_cascades_, 1u, 4u);
    shadows.debug_cascades = this->debug_shadows_;
    builder.set<CascadedShadowPlugin>(shadows);
  }
  if (!this->clustered_lights_ || rt) {
    builder.disable<ClusteredLightPlugin>();
  }
  if (!this->transparent_pbr_ || rt) {
    builder.disable<TransparentPbrPlugin>();
  }

  if (renderer == MainRendererMode::Deferred) {
    DeferredPbrConfig deferred;
    deferred.hdr_target = this->post_process_;
    builder.replace<ForwardPbrPlugin, DeferredPbrPlugin>(deferred);
  } else if (renderer == MainRendererMode::Forward) {
    ForwardPbrConfig forward;
    forward.hdr_target = this->post_process_;
    forward.samples = aa == AntiAliasingMode::Msaa4x ? SampleCount::e4 : SampleCount::e1;
    builder.set<ForwardPbrPlugin>(forward);
  } else {
    builder.disable<ForwardPbrPlugin>();
    builder.disable<SkyboxPlugin>();
    builder.disable<ClusteredLightPlugin>();
    builder.disable<TransparentPbrPlugin>();
    builder.disable<FrustumCullingPlugin>();
    builder.disable<OcclusionCullingPlugin>();
    builder.add<RayTracingScenePlugin>().add<RayTracePbrPlugin>();
  }

  if (!this->skybox_ || rt) {
    builder.disable<SkyboxPlugin>();
  }
  if (rt) {
    builder.disable<Gizmos3dPlugin>();
  }
  if (!this->post_process_) {
    builder.disable<PostProcessPlugin>();
    builder.disable<SsrPlugin>();
    builder.disable<SsgiPlugin>();
    builder.disable<TaaPlugin>();
  } else {
    PostProcessConfig post;
    post.enable_bloom = this->bloom_;
    builder.set<PostProcessPlugin>(post);
  }
  if (!this->frustum_culling_ || rt) {
    builder.disable<FrustumCullingPlugin>();
  }
  if (renderer != MainRendererMode::Deferred || !this->ao_) {
    builder.disable<GtaoPlugin>();
  }
  if (renderer != MainRendererMode::Deferred || !this->screen_space_shadows_) {
    builder.disable<ScreenSpaceShadowsPlugin>();
  }

  if (this->occlusion_ == OcclusionCullingMode::None || rt) {
    builder.disable<OcclusionCullingPlugin>();
  } else if (this->occlusion_ == OcclusionCullingMode::HiZ && aa != AntiAliasingMode::Msaa4x) {
    builder.disable<OcclusionCullingPlugin>();
    builder.add<HiZPlugin>().add<HiZCullingPlugin>();
  }

  if (this->post_process_ && !rt && aa != AntiAliasingMode::Msaa4x) {
    if (aa == AntiAliasingMode::Taa) {
      builder.add<TaaPlugin>();
    }
    if (this->ssr_ || this->ssgi_) {
      if (!builder.contains<HiZPlugin>()) {
        builder.add<HiZPlugin>();
      }
      if (this->ssr_) {
        builder.add<SsrPlugin>();
      }
      if (this->ssgi_) {
        builder.add<SsgiPlugin>();
      }
    }
    if ((this->ssr_ && this->ssr_rt_fallback_) || (this->ssgi_ && this->ssgi_rt_fallback_)) {
      if (!builder.contains<RayTracingScenePlugin>()) {
        builder.add<RayTracingScenePlugin>();
      }
      if (this->ssr_ && this->ssr_rt_fallback_) {
        builder.add<SsrRtFallbackPlugin>();
      }
      if (this->ssgi_ && this->ssgi_rt_fallback_) {
        builder.add<SsgiRtFallbackPlugin>();
      }
    }
  }

  if (this->ui_ || this->debug_ui_) {
    if (!builder.contains<UiRenderPlugin>()) {
      builder.add<UiRenderPlugin>(UiRenderConfig {});
    }
  }
#ifdef HIERRO_DEBUG_UI
  if (this->debug_ui_) {
    add_debug_plugins(builder);
  }
#endif
  return builder;
}

PluginGroupBuilder DefaultPlugins::build_default() {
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
    .add<ScenePlugin>()
    .add<TransformPlugin>()
    .add<AnimationPlugin>()
    .add<PickingPlugin>()
    .add<CascadedShadowPlugin>()
    .add<FrustumCullingPlugin>()
    .add<OcclusionCullingPlugin>()
    .add<ForwardPbrPlugin>()
    .add<ClusteredLightPlugin>()
    .add<TransparentPbrPlugin>()
    .add<Effects3dPlugin>()
    .add<SkyboxPlugin>()
    .add<Gizmos3dPlugin>()
    .add<PostProcessPlugin>()
    .add<GtaoPlugin>()
    .add<ScreenSpaceShadowsPlugin>();
  return builder;
}

DefaultPluginsConfig DefaultPlugins::configure() {
  return {};
}

} // namespace hierro
