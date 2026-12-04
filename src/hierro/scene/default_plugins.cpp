#include "hierro/scene/default_plugins.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include "hierro/scene/deferred_pbr_plugin.hpp"
#include "hierro/scene/forward_pbr_plugin.hpp"
#include "hierro/scene/frustum_culling_plugin.hpp"
#include "hierro/scene/occlusion_culling_plugin.hpp"
#include "hierro/scene/post_process_plugin.hpp"
#include "hierro/scene/taa_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/skybox_plugin.hpp"
#include "hierro/scene/ssrt_plugin.hpp"
#include "hierro/scene/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/window/window_plugin.hpp"
#include <algorithm>
#include <utility>

namespace hierro {

DefaultPlugins::DefaultPlugins(DefaultPluginsConfig config) : config_(std::move(config)) {}

std::string_view DefaultPlugins::name() const {
  return "default_plugins";
}

bool DefaultPlugins::is_group() const {
  return true;
}

hierro::Status DefaultPlugins::build(App& app) {
  if (
    this->config_.renderer == MainRendererMode::Deferred
    && this->config_.aa == AntiAliasingMode::Msaa4x
  ) {
    return hierro::InvalidArgument("deferred renderer does not support MSAA; use TAA or None");
  }
  if (this->config_.aa == AntiAliasingMode::Taa && !this->config_.enable_post_process) {
    return hierro::InvalidArgument("TAA requires post-processing HDR pipeline");
  }
  if (!app.has_plugin<TimePlugin>()) {
    app.add_plugin<TimePlugin>(this->config_.fixed_delta);
  }
  if (this->config_.enable_input && !app.has_plugin<InputPlugin>()) {
    app.add_plugin<InputPlugin>();
  }
  if (this->config_.windowed && !app.has_plugin<WindowPlugin>()) {
    app.add_plugin<WindowPlugin>(this->config_.window);
  }
  if (!app.has_plugin<RenderPlugin>()) {
    app.add_plugin<RenderPlugin>(this->config_.render);
  }
  if (!app.has_plugin<ScenePlugin>()) {
    app.add_plugin<ScenePlugin>();
  }
  if (!app.has_plugin<TransformPlugin>()) {
    app.add_plugin<TransformPlugin>();
  }
  if (
    this->config_.enable_shadows && this->config_.renderer != MainRendererMode::RayTrace
    && !app.has_plugin<CascadedShadowPlugin>()
  ) {
    CascadedShadowConfig shadow;
    shadow.cascade_count = std::clamp(this->config_.shadow_cascades, 1u, 4u);
    shadow.resolution = this->config_.shadow_resolution;
    shadow.debug_cascades = this->config_.debug_shadow_cascades;
    app.add_plugin<CascadedShadowPlugin>(shadow);
  }
  if (this->config_.enable_main_renderer && this->config_.renderer == MainRendererMode::Forward) {
    if (!app.has_plugin<ForwardPbrPlugin>()) {
      ForwardPbrConfig forward;
      forward.hdr_target = this->config_.enable_post_process;
      forward.samples =
        this->config_.aa == AntiAliasingMode::Msaa4x ? SampleCount::e4 : SampleCount::e1;
      app.add_plugin<ForwardPbrPlugin>(forward);
    }
  } else if (
    this->config_.enable_main_renderer && this->config_.renderer == MainRendererMode::Deferred
  ) {
    if (!app.has_plugin<DeferredPbrPlugin>()) {
      DeferredPbrConfig deferred;
      deferred.hdr_target = this->config_.enable_post_process;
      app.add_plugin<DeferredPbrPlugin>(deferred);
    }
  }
  if (this->config_.enable_main_renderer && this->config_.renderer == MainRendererMode::RayTrace) {
    if (!app.has_plugin<RayTracingScenePlugin>()) {
      app.add_plugin<RayTracingScenePlugin>();
    }
    if (!app.has_plugin<RayTracePbrPlugin>()) {
      app.add_plugin<RayTracePbrPlugin>();
    }
    auto& settings = app.world().ensure_resource<RayTraceSettings>();
    settings.requested_backend = this->config_.rt_backend;
  }
  if (
    this->config_.renderer != MainRendererMode::RayTrace && this->config_.enable_skybox
    && !app.has_plugin<SkyboxPlugin>()
  ) {
    app.add_plugin<SkyboxPlugin>();
  }
  if (
    this->config_.enable_ssrt && this->config_.enable_post_process
    && this->config_.aa != AntiAliasingMode::Msaa4x
    && this->config_.renderer != MainRendererMode::RayTrace && !app.has_plugin<SsrtPlugin>()
  ) {
    app.add_plugin<SsrtPlugin>();
  }
  if (
    this->config_.aa == AntiAliasingMode::Taa
    && this->config_.renderer != MainRendererMode::RayTrace && !app.has_plugin<TaaPlugin>()
  ) {
    app.add_plugin<TaaPlugin>();
  }
  if (this->config_.enable_post_process && !app.has_plugin<PostProcessPlugin>()) {
    PostProcessConfig post;
    post.enable_bloom = this->config_.enable_bloom;
    app.add_plugin<PostProcessPlugin>(post);
  }
  if (
    this->config_.enable_frustum_culling && this->config_.renderer != MainRendererMode::RayTrace
    && !app.has_plugin<FrustumCullingPlugin>()
  ) {
    app.add_plugin<FrustumCullingPlugin>();
  }
  if (
    this->config_.enable_occlusion_culling && this->config_.renderer != MainRendererMode::RayTrace
    && !app.has_plugin<OcclusionCullingPlugin>()
  ) {
    app.add_plugin<OcclusionCullingPlugin>();
  }
  return hierro::Ok();
}

} // namespace hierro
