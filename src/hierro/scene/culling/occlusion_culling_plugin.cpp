#include "hierro/scene/culling/occlusion_culling_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/scene_markers.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  struct alignas(16) OcclusionPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    glm::mat4 mvp { 1.f };
  };

  static_assert(sizeof(OcclusionPush) == 80);

  bool intersects_near_plane_or_camera(
    const DrawItem& draw,
    const glm::mat4& view_proj,
    const glm::vec3& camera_pos
  ) {
    if (!draw.local_bounds.valid) {
      return true;
    }
    const glm::vec4 near_plane = scene_internal::extract_frustum_planes(view_proj)[0];

    glm::vec3 world_min(std::numeric_limits<float>::max());
    glm::vec3 world_max(-std::numeric_limits<float>::max());
    float min_distance = std::numeric_limits<float>::max();
    float max_distance = -std::numeric_limits<float>::max();
    const glm::vec3& local_min = draw.local_bounds.aabb_min;
    const glm::vec3& local_max = draw.local_bounds.aabb_max;
    for (uint32_t index = 0; index < 8; ++index) {
      const glm::vec3 corner {
        (index & 1u) != 0u ? local_max.x : local_min.x,
        (index & 2u) != 0u ? local_max.y : local_min.y,
        (index & 4u) != 0u ? local_max.z : local_min.z,
      };
      const glm::vec3 world = glm::vec3(draw.model * glm::vec4(corner, 1.f));
      world_min = glm::min(world_min, world);
      world_max = glm::max(world_max, world);
      const float distance = glm::dot(glm::vec3(near_plane), world) + near_plane.w;
      min_distance = std::min(min_distance, distance);
      max_distance = std::max(max_distance, distance);
    }

    constexpr float kMargin = 0.05f;
    const bool crosses_near_plane = min_distance <= kMargin && max_distance >= -kMargin;
    const bool camera_inside = camera_pos.x >= world_min.x - kMargin
      && camera_pos.x <= world_max.x + kMargin && camera_pos.y >= world_min.y - kMargin
      && camera_pos.y <= world_max.y + kMargin && camera_pos.z >= world_min.z - kMargin
      && camera_pos.z <= world_max.z + kMargin;
    return crosses_near_plane || camera_inside;
  }

  glm::mat4 aabb_matrix(const MeshBounds& bounds) {
    const glm::vec3 size = glm::max(bounds.aabb_max - bounds.aabb_min, glm::vec3(1e-4f));
    const glm::vec3 center = (bounds.aabb_min + bounds.aabb_max) * 0.5f;
    return glm::translate(glm::mat4(1.f), center) * glm::scale(glm::mat4(1.f), size);
  }

  void prune_history(
    std::unordered_map<uint64_t, std::vector<uint32_t>>& history,
    uint64_t current_generation
  ) {
    for (auto it = history.begin(); it != history.end();) {
      if (current_generation > it->first && current_generation - it->first > 16u) {
        it = history.erase(it);
      } else {
        ++it;
      }
    }
  }
} // namespace

namespace {

void draw_occlusion_debug_panel(World& world, DebugUi& ui) {
  auto* settings = world.try_resource<OcclusionCullingSettings>();
  if (!settings) {
    return;
  }
  ui.checkbox("Enabled", settings->enabled);
  if (const auto* stats = world.try_resource<CullingStats>(); stats) {
    ui.text(
      "Total: " + std::to_string(stats->total_draws)
      + "  Visible: " + std::to_string(stats->visible_draws)
    );
    ui.text("Occlusion culled: " + std::to_string(stats->occlusion_culled));
  }
}

} // namespace

struct OcclusionCullingPlugin::State {
  MeshAddress proxy {};
  std::unordered_map<uint32_t, uint8_t> occluded_streak;
  std::unordered_map<uint64_t, std::vector<uint32_t>> generation_entities;
  uint64_t last_applied_generation = 0;

  hierro::Status setup_pass(World& world, const OcclusionCullingConfig& config) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& renderer = render->get_renderer();
    HIERRO_RETURN_IF_ERROR(
      renderer.enable_occlusion_queries(std::max(1u, config.max_queries))
    );

    auto& resources = render->resources();
    auto proxy_handle = resources.find_mesh("hierro_occlusion_proxy");
    if (!proxy_handle) {
      HIERRO_ASSIGN_OR_RETURN(
        proxy_handle,
        resources.add_mesh("hierro_occlusion_proxy", MeshData::cube())
      );
    }
    HIERRO_ASSIGN_OR_RETURN(this->proxy, resources.mesh_address(proxy_handle));

    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    const auto depth = targets.main_depth;
    if (depth == ImageId{}) {
      return hierro::Ok();
    }
    graph.export_image(depth);

    World* world_ptr = &world;
    auto& pass = graph.add_pass("occlusion_query");
    pass.set_phase(render_phases::kMainOpaque);
    pass.write_depth(DepthAttachment { depth, LoadOp::eLoad, 0.f, 0 });
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      config.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .depth_test = true,
        .depth_write = false,
        .depth_bias = true,
        .depth_bias_constant = 2.0f,
        .depth_bias_slope = 1.0f,
        .samples = graph.image_samples(depth),
        .fragment_entry = "",
      }
    ));
    State* state_ptr = this;
    const uint32_t max_queries = config.max_queries;
    pass.on_execute(
      [state_ptr, world_ptr, max_queries](RenderContext& ctx) -> hierro::Status {
        return state_ptr->execute_queries(*world_ptr, ctx, max_queries);
      }
    );
    return hierro::Ok();
  }

  hierro::Status execute_queries(
    World& world,
    RenderContext& ctx,
    uint32_t max_queries
  ) {
    const auto* settings = world.try_resource<OcclusionCullingSettings>();
    if (settings && !settings->enabled) {
      return hierro::Ok();
    }
    const auto& camera = world.resource<FrameCamera>();
    const auto& draws = world.resource<FrameDraws>();
    const auto& visible_draws = world.resource<VisibleDraws>();
    auto& renderer = world.resource<RenderDevice>().get_renderer();
    const uint64_t generation = renderer.current_occlusion_generation();
    const uint32_t query_limit = std::min(
      max_queries,
      static_cast<uint32_t>(visible_draws.occlusion_candidates.size())
    );
    std::vector<uint32_t> queried_entities;
    queried_entities.reserve(query_limit);
    uint32_t query_index = 0;
    for (const uint32_t draw_index : visible_draws.occlusion_candidates) {
      if (query_index >= query_limit) {
        break;
      }
      if (draw_index >= draws.items.size()) {
        continue;
      }
      const auto& draw = draws.items[draw_index];
      if (draw.alpha_mode == AlphaMode::Blend || !draw.local_bounds.valid) {
        continue;
      }
      const glm::mat4 mvp =
        camera.proj * camera.view * draw.model * aabb_matrix(draw.local_bounds);
      HIERRO_RETURN_IF_ERROR(ctx.begin_occlusion_query(query_index));
      ctx.push_data(
        OcclusionPush {
          this->proxy.verts,
          this->proxy.indices,
          mvp,
        }
      );
      ctx.draw(this->proxy.index_count);
      HIERRO_RETURN_IF_ERROR(ctx.end_occlusion_query(query_index));
      queried_entities.push_back(draw.entity_id);
      ++query_index;
    }
    if (!queried_entities.empty()) {
      this->generation_entities[generation] = std::move(queried_entities);
      prune_history(this->generation_entities, generation);
    }
    return hierro::Ok();
  }

  void apply_readback(const OcclusionQueryResults& readback) {
    if (readback.generation != 0 && readback.generation != this->last_applied_generation) {
      this->last_applied_generation = readback.generation;
      const auto found = this->generation_entities.find(readback.generation);
      if (found != this->generation_entities.end()) {
        const size_t count =
          std::min({ found->second.size(), readback.samples.size(), readback.available.size() });
        for (size_t i = 0; i < count; ++i) {
          if (readback.available[i] == 0) {
            continue;
          }
          auto& streak = this->occluded_streak[found->second[i]];
          if (readback.samples[i] > 0) {
            streak = 0;
          } else {
            streak = static_cast<uint8_t>(std::min<uint32_t>(uint32_t(streak) + 1u, 255u));
          }
        }
      }
    }
  }

  uint32_t filter_visible_draws(
    const FrameCamera& camera,
    const FrameDraws& draws,
    VisibleDraws& visible_draws
  ) {
    std::vector<uint32_t> visible;
    visible.reserve(visible_draws.visible.size());
    uint32_t occlusion_culled = 0;
    for (const uint32_t draw_index : visible_draws.visible) {
      if (draw_index >= draws.items.size()) {
        continue;
      }
      const auto& draw = draws.items[draw_index];
      if (draw.alpha_mode == AlphaMode::Blend) {
        visible.push_back(draw_index);
        continue;
      }
      bool draw_visible = true;
      if (draw.local_bounds.valid) {
        auto streak = this->occluded_streak.find(draw.entity_id);
        const bool near_plane_or_camera =
          intersects_near_plane_or_camera(draw, camera.view_proj_unjittered, camera.camera_pos);
        if (streak != this->occluded_streak.end()) {
          if (near_plane_or_camera) {
            streak->second = 0;
          } else if (streak->second >= 2) {
            draw_visible = false;
          }
        }
      }
      if (draw_visible) {
        visible.push_back(draw_index);
      } else {
        ++occlusion_culled;
      }
    }
    visible_draws.visible = std::move(visible);
    return occlusion_culled;
  }

  void prune_inactive_streaks(const FrameDraws& draws, const VisibleDraws& visible_draws) {
    std::unordered_set<uint32_t> active_entities;
    active_entities.reserve(visible_draws.occlusion_candidates.size());
    for (const uint32_t draw_index : visible_draws.occlusion_candidates) {
      if (
        draw_index < draws.items.size() && draws.items[draw_index].alpha_mode != AlphaMode::Blend
      ) {
        active_entities.insert(draws.items[draw_index].entity_id);
      }
    }
    for (auto it = this->occluded_streak.begin();
         it != this->occluded_streak.end();) {
      if (!active_entities.contains(it->first)) {
        it = this->occluded_streak.erase(it);
      } else {
        ++it;
      }
    }
  }

  hierro::Status extract_visibility(World& world) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    const auto* settings = world.try_resource<OcclusionCullingSettings>();
    if (settings && !settings->enabled) {
      if (auto* stats = world.try_resource<CullingStats>(); stats) {
        stats->occlusion_culled = 0;
        stats->visible_draws = static_cast<uint32_t>(world.resource<VisibleDraws>().visible.size());
      }
      return hierro::Ok();
    }
    const auto& camera = world.resource<FrameCamera>();
    const auto& draws = world.resource<FrameDraws>();
    auto& visible_draws = world.resource<VisibleDraws>();
    auto& stats = world.resource<CullingStats>();
    const auto& readback = render->get_renderer().occlusion_results();
    this->apply_readback(readback);
    const uint32_t occlusion_culled =
      this->filter_visible_draws(camera, draws, visible_draws);
    this->prune_inactive_streaks(draws, visible_draws);
    stats.total_draws = static_cast<uint32_t>(draws.items.size());
    stats.occlusion_culled = occlusion_culled;
    stats.visible_draws = static_cast<uint32_t>(visible_draws.visible.size());
    return hierro::Ok();
  }
};

OcclusionCullingPlugin::OcclusionCullingPlugin(OcclusionCullingConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

OcclusionCullingPlugin::~OcclusionCullingPlugin() = default;

std::string_view OcclusionCullingPlugin::name() const {
  return "occlusion_culling";
}

std::vector<PluginId> OcclusionCullingPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<PluginId> OcclusionCullingPlugin::after_plugins() const {
  return { plugin_id<FrustumCullingPlugin>() };
}

hierro::Status OcclusionCullingPlugin::build(App& app) {
  if (app.world().has_resource<OcclusionCullingPluginMarker>()) {
    return hierro::InvalidArgument("an occlusion culling plugin is already registered");
  }
  app.world().ensure_resource<OcclusionCullingPluginMarker>();
  app.world().ensure_resource<CullingStats>();
  app.world().ensure_resource<OcclusionCullingSettings>();
  app.world().ensure_resource<OcclusionCullingInfo>().hardware_query = true;

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Occlusion Culling",
      124,
      false,
      draw_occlusion_debug_panel
    );
  });

  app
    .add_system(Stage::Startup, [this](World& world) -> hierro::Status {
      return this->state_->setup_pass(world, this->config_);
    })
    .in_set<render_startup_sets::PostMain>();

  app.add_system(Stage::RenderExtract, [this](World& world) -> hierro::Status {
    return this->state_->extract_visibility(world);
  });
  return hierro::Ok();
}

} // namespace hierro
