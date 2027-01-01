#pragma once

#include "hierro/default_plugins.hpp"
#include "hierro/scene.hpp"
#include "hierro/core/base/function.hpp"

namespace hierro::test_support {

struct DefaultPluginsOptions {
  bool windowed = true;
  RenderConfig render {};
  MainRendererMode renderer = MainRendererMode::Forward;
  SampleCount msaa = SampleCount::e1;
  OcclusionCullingMode occlusion_mode = OcclusionCullingMode::HardwareQuery;
  bool enable_shadows = true;
  uint32_t shadow_cascades = 4;
  bool enable_shader_hot_reload = true;
  bool rt_fallback = false;
};

inline hierro::StatusOr<PluginGroupBuilder>
build_default_plugins(const DefaultPluginsOptions& options) {
  if (options.renderer == MainRendererMode::Deferred && options.msaa != SampleCount::e1) {
    return hierro::InvalidArgument("deferred renderer does not support MSAA");
  }

  PbrConfig pbr;
  pbr.renderer = options.renderer;
  pbr.msaa = options.msaa;
  pbr.occlusion = options.occlusion_mode;
  pbr.shadow_cascades = options.shadow_cascades;
  pbr.shadows = options.enable_shadows;
  pbr.rt_fallback = options.rt_fallback;

  auto builder = DefaultPlugins {}.set<RenderPlugin>(options.render).set<PbrPlugin>(pbr);
  if (!options.windowed) {
    builder.disable<WindowPlugin>();
  }
  if (!options.enable_shader_hot_reload) {
    builder.disable<ShaderHotReloadPlugin>();
  }
  return builder;
}

} // namespace hierro::test_support
