#include "hierro/core/debug_panel.hpp"
#include "hierro/core/world.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/asset_server.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include "hierro/scene/pbr/clustered_light_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include <string>

namespace hierro {
namespace {
  void add_panel(DebugPanelRegistry& registry, std::string title, int order, DebugPanelDraw draw) {
    registry.add_panel(std::move(title), order, false, std::move(draw));
  }
} // namespace

void register_scene_debug_panels(World& world) {
  auto& registry = world.ensure_resource<DebugPanelRegistry>();
  if (world.try_resource<FrameCamera>()) {
    add_panel(registry, "Camera", 100, [](World& w, DebugUi& ui) {
      const auto* camera = w.try_resource<FrameCamera>();
      if (!camera) {
        return;
      }
      ui.text(
        "Position: " + std::to_string(camera->camera_pos.x) + ", "
        + std::to_string(camera->camera_pos.y) + ", " + std::to_string(camera->camera_pos.z)
      );
      ui.text("FOV: " + std::to_string(camera->fov_y_deg));
    });
  }
  if (world.try_resource<Environment>() || world.try_resource<FrameLights>()) {
    add_panel(registry, "Lighting & Environment", 110, [](World& w, DebugUi& ui) {
      if (auto* environment = w.try_resource<Environment>(); environment) {
        ui.checkbox("Draw skybox", environment->draw_skybox);
        ui.slider_float("IBL intensity", environment->ibl_intensity, 0.f, 2.f);
      }
      if (const auto* lights = w.try_resource<FrameLights>(); lights) {
        ui.text("Local lights: " + std::to_string(lights->local_lights.size()));
      }
      if (const auto* clustered = w.try_resource<FrameClusteredLights>(); clustered) {
        ui.text(clustered->valid ? "Clustered culling: enabled" : "Clustered culling: pending");
      }
    });
  }
  if (world.try_resource<CullingStats>()) {
    add_panel(registry, "Culling", 120, [](World& w, DebugUi& ui) {
      const auto* stats = w.try_resource<CullingStats>();
      if (!stats) {
        return;
      }
      ui.text(
        "Total: " + std::to_string(stats->total_draws)
        + "  Visible: " + std::to_string(stats->visible_draws)
      );
      ui.text(
        "Frustum: " + std::to_string(stats->frustum_culled)
        + "  Occlusion: " + std::to_string(stats->occlusion_culled)
      );
    });
  }
  if (world.try_resource<AssetServer>()) {
    add_panel(registry, "Asset Server", 130, [](World& w, DebugUi& ui) {
      const auto* server = w.try_resource<AssetServer>();
      if (!server) {
        return;
      }
      const auto stats = server->stats();
      ui.text(
        "Total: " + std::to_string(stats.total) + "  Loading: " + std::to_string(stats.loading)
        + "  Loaded: " + std::to_string(stats.loaded) + "  Failed: " + std::to_string(stats.failed)
      );
      if (!stats.last_error.empty()) {
        ui.text("Last error: " + stats.last_error);
      }
    });
  }
  if (auto* shadows = world.try_resource<CascadedShadowSettings>(); shadows) {
    add_panel(registry, "Cascaded Shadows", 140, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<CascadedShadowSettings>();
      if (!settings) {
        return;
      }
      ui.slider_float("Split lambda", settings->split_lambda, 0.f, 1.f);
      ui.slider_float("Max distance", settings->max_distance, 5.f, 150.f);
      ui.slider_float("Blend", settings->cascade_blend, 0.f, 0.3f);
      ui.checkbox("Debug cascades", settings->debug_cascades);
    });
  }
  if (auto* taa = world.try_resource<TaaSettings>(); taa) {
    add_panel(registry, "Anti-Aliasing (TAA)", 150, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<TaaSettings>();
      if (settings) {
        ui.checkbox("Enabled", settings->enabled);
        ui.slider_float("Blend", settings->blend_factor, 0.01f, 1.f);
      }
    });
  }
  if (auto* post = world.try_resource<PostProcessSettings>(); post) {
    add_panel(registry, "Post-Processing", 160, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<PostProcessSettings>();
      if (!settings) {
        return;
      }
      ui.slider_float("Exposure", settings->exposure, 0.1f, 4.f);
      ui.checkbox("Bloom enabled", settings->bloom_enabled);
      ui.slider_float("Bloom threshold", settings->bloom_threshold, 0.f, 4.f);
      ui.slider_float("Bloom intensity", settings->bloom_intensity, 0.f, 1.f);
    });
  }
  if (auto* rt = world.try_resource<RayTraceSettings>(); rt) {
    add_panel(registry, "Ray Tracing", 170, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<RayTraceSettings>();
      if (!settings) {
        return;
      }
      int bounces = static_cast<int>(settings->max_bounces);
      if (ui.slider_int("Max bounces", bounces, 1, 4)) {
        settings->max_bounces = static_cast<uint32_t>(bounces);
      }
      ui.checkbox("Accumulation", settings->enable_accumulation);
      if (ui.button("Reset accumulation")) {
        settings->reset_accumulation = true;
      }
    });
  }
  if (auto* ssr = world.try_resource<SsrSettings>(); ssr) {
    add_panel(registry, "SSR", 180, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<SsrSettings>();
      if (!settings) {
        return;
      }
      ui.push_id("ssr");
      ui.checkbox("Enabled", settings->enabled);
      ui.slider_float("Intensity", settings->intensity, 0.f, 2.f);
      ui.slider_float("Max distance", settings->max_distance, 1.f, 100.f);
      if (auto* fallback = w.try_resource<SsrRtFallbackSettings>(); fallback) {
        ui.checkbox("RT fallback", fallback->enabled);
      }
      ui.pop_id();
    });
  }
  add_panel(registry, "Animation", 195, [](World& w, DebugUi& ui) {
    auto& registry = w.registry();
    auto view = registry.view<AnimationPlayer>();
    if (view.empty()) {
      return;
    }
    const auto entity = *view.begin();
    if (!registry.valid(entity)) {
      return;
    }
    auto& player = view.get<AnimationPlayer>(entity);
    const auto* clips = w.try_resource<Assets<AnimationClip>>();
    const auto* clip = clips ? clips->get(player.active_clip) : nullptr;
    if (!clip) {
      ui.text_muted("No active animation");
      return;
    }
    ui.text("Clip: " + clip->name);
    ui.text("Time: " + std::to_string(player.time) + " / " + std::to_string(clip->duration));
    ui.checkbox("Playing", player.playing);
    ui.slider_float("Speed", player.speed, 0.f, 3.f);
    ui.checkbox("Loop", player.looping);
    if (ui.button("Restart")) {
      player.time = 0.f;
      player.previous_clip = {};
      player.crossfade_duration = 0.f;
      player.playing = true;
    }
  });
  if (auto* ssgi = world.try_resource<SsgiSettings>(); ssgi) {
    add_panel(registry, "SSGI", 190, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<SsgiSettings>();
      if (!settings) {
        return;
      }
      ui.push_id("ssgi");
      ui.checkbox("Enabled", settings->enabled);
      ui.slider_float("Intensity", settings->intensity, 0.f, 2.f);
      ui.slider_float("Max distance", settings->max_distance, 1.f, 100.f);
      if (auto* fallback = w.try_resource<SsgiRtFallbackSettings>(); fallback) {
        ui.checkbox("RT fallback", fallback->enabled);
      }
      ui.pop_id();
    });
  }
}

} // namespace hierro
