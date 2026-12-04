#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/system_param.hpp"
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
  app
    .add_system(
      Stage::RenderExtract,
      [](
        Res<FrameCamera> camera,
        Res<FrameDraws> draws,
        ResMut<VisibleDraws> visible_draws,
        ResMut<CullingStats> stats
      ) -> hierro::Status {
        const auto planes = scene_internal::extract_frustum_planes(camera->view_proj_unjittered);

        std::vector<uint32_t> visible;
        std::vector<uint32_t> candidates;
        visible.reserve(visible_draws->visible.size());
        candidates.reserve(visible_draws->occlusion_candidates.size());
        uint32_t frustum_culled = 0;
        for (const uint32_t draw_index : visible_draws->visible) {
          if (draw_index >= draws->items.size()) {
            continue;
          }
          const auto& draw = draws->items[draw_index];
          const bool culled = draw.local_bounds.valid
            && !scene_internal::sphere_in_frustum(
                                planes,
                                draw.world_sphere_center,
                                draw.world_sphere_radius
            );
          if (culled) {
            ++frustum_culled;
          } else {
            visible.push_back(draw_index);
            candidates.push_back(draw_index);
          }
        }
        visible_draws->visible = std::move(visible);
        visible_draws->occlusion_candidates = std::move(candidates);
        stats->total_draws = static_cast<uint32_t>(draws->items.size());
        stats->frustum_culled = frustum_culled;
        stats->occlusion_culled = 0;
        stats->visible_draws = static_cast<uint32_t>(visible_draws->visible.size());
        return hierro::Ok();
      }
    )
    .in_set<ExtractCullingSet>()
    .after<ExtractCoreSet>();
  return hierro::Ok();
}

} // namespace hierro
