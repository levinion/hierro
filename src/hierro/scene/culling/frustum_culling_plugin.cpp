#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/task_pool.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace hierro {

std::string_view FrustumCullingPlugin::name() const {
  return "frustum_culling";
}

std::vector<PluginId> FrustumCullingPlugin::requires_plugins() const {
  return { plugin_id<ScenePlugin>() };
}

std::vector<PluginId> FrustumCullingPlugin::after_plugins() const {
  return { plugin_id<ScenePlugin>() };
}

hierro::Status FrustumCullingPlugin::build(App& app) {
  app.world().ensure_resource<CullingStats>();
  app.world().ensure_resource<FrustumCullingSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Frustum Culling",
      120,
      false,
      [](World& w, DebugUi& ui) {
        auto* settings = w.try_resource<FrustumCullingSettings>();
        if (!settings) {
          return;
        }
        ui.checkbox("Enabled", settings->enabled);
        if (const auto* stats = w.try_resource<CullingStats>(); stats) {
          ui.text(
            "Total: " + std::to_string(stats->total_draws)
            + "  Visible: " + std::to_string(stats->visible_draws)
          );
          ui.text("Frustum culled: " + std::to_string(stats->frustum_culled));
        }
      }
    );
  });
  auto* pool = &app.task_pool();
  app
    .add_system(
      Stage::RenderExtract,
      [pool](World& world) -> hierro::Status {
        const auto& camera = world.resource<FrameCamera>();
        const auto& draws = world.resource<FrameDraws>();
        auto& visible_draws = world.resource<VisibleDraws>();
        auto& stats = world.resource<CullingStats>();
        const auto& settings = world.resource<FrustumCullingSettings>();
        if (!settings.enabled) {
          visible_draws.visible = visible_draws.occlusion_candidates;
          stats.total_draws = static_cast<uint32_t>(draws.items.size());
          stats.frustum_culled = 0;
          stats.occlusion_culled = 0;
          stats.visible_draws = static_cast<uint32_t>(visible_draws.visible.size());
          return hierro::Ok();
        }
        const auto planes = scene_internal::extract_frustum_planes(camera.view_proj_unjittered);

        const auto& candidates = visible_draws.visible;
        std::vector<uint8_t> culled(candidates.size(), 0);
        const auto cull_range = [&](size_t begin, size_t end) {
          for (size_t i = begin; i < end; ++i) {
            const uint32_t draw_index = candidates[i];
            if (draw_index >= draws.items.size()) {
              culled[i] = 1;
              continue;
            }
            const auto& draw = draws.items[draw_index];
            culled[i] = draw.local_bounds.valid
              && !scene_internal::sphere_in_frustum(
                          planes,
                          draw.world_sphere_center,
                          draw.world_sphere_radius
              );
          }
        };
        if (draws.items.size() >= 256) {
          pool->parallel_for(candidates.size(), 64, cull_range);
        } else {
          cull_range(0, candidates.size());
        }

        std::vector<uint32_t> visible;
        std::vector<uint32_t> occlusion_candidates;
        visible.reserve(candidates.size());
        occlusion_candidates.reserve(candidates.size());
        uint32_t frustum_culled = 0;
        for (size_t i = 0; i < candidates.size(); ++i) {
          const uint32_t draw_index = candidates[i];
          if (draw_index >= draws.items.size()) {
            continue;
          }
          if (culled[i]) {
            ++frustum_culled;
          } else {
            visible.push_back(draw_index);
            occlusion_candidates.push_back(draw_index);
          }
        }
        visible_draws.visible = std::move(visible);
        visible_draws.occlusion_candidates = std::move(occlusion_candidates);
        stats.total_draws = static_cast<uint32_t>(draws.items.size());
        stats.frustum_culled = frustum_culled;
        stats.occlusion_culled = 0;
        stats.visible_draws = static_cast<uint32_t>(visible_draws.visible.size());
        return hierro::Ok();
      }
    )
    .reads<FrameCamera, FrameDraws, FrustumCullingSettings>()
    .writes<VisibleDraws, CullingStats>()
    .in_set<ExtractCullingSet>()
    .after<ExtractCoreSet>();
  return hierro::Ok();
}
} // namespace hierro
