#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/window/window.hpp"
#include <optional>

namespace hierro {

enum class MainRendererMode : uint8_t { Forward, Deferred, RayTrace };
enum class AntiAliasingMode : uint8_t { None, Msaa4x, Taa };
enum class OcclusionCullingMode : uint8_t { None = 0, HardwareQuery = 1, HiZ = 2 };

struct DefaultPluginsConfig {
  bool windowed = true;
  WindowConfig window {};
  RenderConfig render {};
  std::optional<float> fixed_delta = std::nullopt;
  bool enable_input = true;
  bool enable_shadows = true;
  bool enable_frustum_culling = true;
  // Legacy switch; occlusion_mode selects the implementation when true.
  bool enable_occlusion_culling = true;
  OcclusionCullingMode occlusion_mode = OcclusionCullingMode::HardwareQuery;
  uint32_t shadow_cascades = 4;
  uint32_t shadow_resolution = 2048;
  bool debug_shadow_cascades = false;
  bool enable_main_renderer = true;
  MainRendererMode renderer = MainRendererMode::Forward;
  AntiAliasingMode aa = AntiAliasingMode::None;
  bool enable_skybox = true;
  bool enable_post_process = true;
  bool enable_bloom = true;
  bool enable_ssr = false;
  bool enable_ssgi = false;
  bool enable_ssr_rt_fallback = false;
  bool enable_ssgi_rt_fallback = false;
  bool enable_clustered_lights = true;
  bool enable_transparent_pbr = true;
  bool enable_shader_hot_reload = true;
  bool enable_async_assets = true;
  RayTraceBackend rt_backend = RayTraceBackend::Auto;
};

class DefaultPlugins final: public Plugin {
public:
  explicit DefaultPlugins(DefaultPluginsConfig config = {});

  std::string_view name() const override;
  bool is_group() const override;
  hierro::Status build(App& app) override;

private:
  DefaultPluginsConfig config_;
};

} // namespace hierro
