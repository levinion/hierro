#include "hierro/scene/frustum_culling_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/scene/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  std::array<glm::vec4, 6> extract_planes(const glm::mat4& matrix) {
    const auto row = [&matrix](int index) {
      return glm::vec4(matrix[0][index], matrix[1][index], matrix[2][index], matrix[3][index]);
    };
    std::array<glm::vec4, 6> planes {
      row(2), // near, Vulkan [0, 1] depth
      row(3) - row(2), // far
      row(3) + row(0), // left
      row(3) - row(0), // right
      row(3) + row(1), // bottom
      row(3) - row(1), // top
    };
    for (auto& plane : planes) {
      const float length = glm::length(glm::vec3(plane));
      if (length > 1e-8f) {
        plane /= length;
      }
    }
    return planes;
  }
} // namespace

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
  app.add_system(Stage::RenderExtract, [](World& world) -> hierro::Status {
    const auto& camera = world.resource<FrameCamera>();
    const auto& draws = world.resource<FrameDraws>();
    auto& visible_draws = world.resource<VisibleDraws>();
    auto& stats = world.resource<CullingStats>();
    const auto planes = extract_planes(camera.view_proj_unjittered);

    std::vector<uint32_t> visible;
    std::vector<uint32_t> candidates;
    visible.reserve(visible_draws.visible.size());
    candidates.reserve(visible_draws.occlusion_candidates.size());
    uint32_t frustum_culled = 0;
    for (const uint32_t draw_index : visible_draws.visible) {
      if (draw_index >= draws.items.size()) {
        continue;
      }
      const auto& draw = draws.items[draw_index];
      bool culled = false;
      if (draw.local_bounds.valid) {
        for (const auto& plane : planes) {
          if (
            glm::dot(glm::vec3(plane), draw.world_sphere_center) + plane.w
            < -draw.world_sphere_radius
          ) {
            culled = true;
            break;
          }
        }
      }
      if (culled) {
        ++frustum_culled;
      } else {
        visible.push_back(draw_index);
        candidates.push_back(draw_index);
      }
    }
    visible_draws.visible = std::move(visible);
    visible_draws.occlusion_candidates = std::move(candidates);
    stats.total_draws = static_cast<uint32_t>(draws.items.size());
    stats.frustum_culled = frustum_culled;
    stats.occlusion_culled = 0;
    stats.visible_draws = static_cast<uint32_t>(visible_draws.visible.size());
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
