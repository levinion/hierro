#pragma once

#include "hierro/scene.hpp"
#include "hierro/default_plugins.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/sss_plugin.hpp"
#include "hierro/core/function.hpp"

namespace hierro::test_support {

struct DefaultPluginsOptions {
  bool windowed = true;
  RenderConfig render {};
  MainRendererMode renderer = MainRendererMode::Forward;
  AntiAliasingMode aa = AntiAliasingMode::None;
  bool enable_ssr = false;
  bool enable_ssgi = false;
  bool enable_ssr_rt_fallback = false;
  bool enable_ssgi_rt_fallback = false;
  bool enable_post_process = true;
  bool enable_shadows = true;
  bool enable_clustered_lights = true;
  bool enable_transparent_pbr = true;
  bool enable_ao = true;
  bool enable_screen_space_shadows = true;
  bool enable_shader_hot_reload = true;
  bool enable_frustum_culling = true;
  bool enable_occlusion_culling = true;
  OcclusionCullingMode occlusion_mode = OcclusionCullingMode::HardwareQuery;
  uint32_t shadow_cascades = 4;
  uint32_t shadow_resolution = 2048;
  bool debug_shadow_cascades = false;
  RayTraceBackend rt_backend = RayTraceBackend::Auto;
};

inline hierro::StatusOr<PluginGroupBuilder>
build_default_plugins(const DefaultPluginsOptions& options) {
  if (options.renderer == MainRendererMode::Deferred && options.aa == AntiAliasingMode::Msaa4x) {
    return hierro::InvalidArgument("deferred renderer does not support MSAA");
  }
  if (options.aa == AntiAliasingMode::Taa && !options.enable_post_process) {
    return hierro::InvalidArgument("TAA requires post-processing");
  }
  auto builder = DefaultPlugins::build_default();
  if (!options.windowed) {
    builder.disable<WindowPlugin>();
  }
  builder.set<RenderPlugin>(options.render);
  if (!options.enable_shadows || options.renderer == MainRendererMode::RayTrace) {
    builder.disable<CascadedShadowPlugin>();
  }
  if (!options.enable_clustered_lights) {
    builder.disable<ClusteredLightPlugin>();
  }
  if (!options.enable_transparent_pbr) {
    builder.disable<TransparentPbrPlugin>();
  }
  if (!options.enable_shader_hot_reload) {
    builder.disable<ShaderHotReloadPlugin>();
  }
  if (!options.enable_frustum_culling) {
    builder.disable<FrustumCullingPlugin>();
  }
  if (!options.enable_post_process) {
    builder.disable<PostProcessPlugin>();
    builder.disable<SsrPlugin>();
    builder.disable<SsgiPlugin>();
    builder.disable<TaaPlugin>();
  }
  if (options.renderer == MainRendererMode::Deferred) {
    if (!options.enable_ao) {
      builder.disable<GtaoPlugin>();
    }
    if (!options.enable_screen_space_shadows) {
      builder.disable<ScreenSpaceShadowsPlugin>();
    }
    DeferredPbrConfig deferred;
    deferred.hdr_target = options.enable_post_process;
    builder.replace<ForwardPbrPlugin, DeferredPbrPlugin>(deferred);
  } else if (options.renderer == MainRendererMode::Forward) {
    ForwardPbrConfig forward;
    forward.hdr_target = options.enable_post_process;
    forward.samples = options.aa == AntiAliasingMode::Msaa4x ? SampleCount::e4 : SampleCount::e1;
    builder.set<ForwardPbrPlugin>(forward);
  } else {
    builder.disable<GtaoPlugin>();
    builder.disable<ScreenSpaceShadowsPlugin>();
    builder.disable<ForwardPbrPlugin>();
    builder.disable<SkyboxPlugin>();
    builder.disable<ClusteredLightPlugin>();
    builder.disable<TransparentPbrPlugin>();
    builder.disable<FrustumCullingPlugin>();
    builder.disable<OcclusionCullingPlugin>();
    builder.add<RayTracingScenePlugin>();
    builder.add<RayTracePbrPlugin>();
  }
  if (
    options.enable_post_process && options.renderer != MainRendererMode::RayTrace
    && options.aa != AntiAliasingMode::Msaa4x
  ) {
    if (options.enable_ssr || options.enable_ssgi) {
      if (!builder.contains<HiZPlugin>()) {
        builder.add<HiZPlugin>();
      }
      if (options.enable_ssr) {
        builder.add<SsrPlugin>();
      }
      if (options.enable_ssgi) {
        builder.add<SsgiPlugin>();
      }
    }
    if (
      (options.enable_ssr && options.enable_ssr_rt_fallback)
      || (options.enable_ssgi && options.enable_ssgi_rt_fallback)
    ) {
      if (!builder.contains<RayTracingScenePlugin>()) {
        builder.add<RayTracingScenePlugin>();
      }
      if (options.enable_ssr && options.enable_ssr_rt_fallback) {
        builder.add<SsrRtFallbackPlugin>();
      }
      if (options.enable_ssgi && options.enable_ssgi_rt_fallback) {
        builder.add<SsgiRtFallbackPlugin>();
      }
    }
    if (options.aa == AntiAliasingMode::Taa) {
      builder.add<TaaPlugin>();
    }
  }
  if (options.enable_occlusion_culling && options.renderer != MainRendererMode::RayTrace) {
    if (
      options.occlusion_mode == OcclusionCullingMode::HiZ && options.aa != AntiAliasingMode::Msaa4x
    ) {
      builder.disable<OcclusionCullingPlugin>();
      builder.add<HiZPlugin>().add<HiZCullingPlugin>();
    } else if (options.occlusion_mode == OcclusionCullingMode::None) {
      builder.disable<OcclusionCullingPlugin>();
    }
  } else {
    builder.disable<OcclusionCullingPlugin>();
  }
  return builder;
}

} // namespace hierro::test_support
