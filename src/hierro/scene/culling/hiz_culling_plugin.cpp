#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/scene_markers.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <array>
#include <memory>
#include <string>
#include <utility>

namespace hierro {
namespace {
  constexpr uint32_t kHiZLevels = 6;
} // namespace

struct HiZCullingPlugin::State {
  std::array<ImageId, kHiZLevels> hiz_prev {};
  bool available = false;
};

HiZCullingPlugin::HiZCullingPlugin(HiZCullingConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

HiZCullingPlugin::~HiZCullingPlugin() = default;

std::string_view HiZCullingPlugin::name() const {
  return "hiz_culling";
}

std::vector<PluginId> HiZCullingPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>(), plugin_id<HiZPlugin>() };
}

std::vector<PluginId> HiZCullingPlugin::after_plugins() const {
  return { plugin_id<FrustumCullingPlugin>() };
}

hierro::Status HiZCullingPlugin::build(App& app) {
  if (app.world().has_resource<OcclusionCullingPluginMarker>()) {
    return hierro::InvalidArgument("an occlusion culling plugin is already registered");
  }
  app.world().ensure_resource<OcclusionCullingPluginMarker>();
  app.world().ensure_resource<CullingStats>();
  app.world().ensure_resource<HiZCullingSettings>();
  app.world().ensure_resource<OcclusionCullingInfo>().two_phase_hiz = true;
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Hi-Z Culling", 122, false, [](World& w, DebugUi& ui) {
      auto* settings = w.try_resource<HiZCullingSettings>();
      if (!settings) {
        return;
      }
      ui.checkbox("Enabled", settings->enabled);
      if (const auto* stats = w.try_resource<CullingStats>(); stats) {
        ui.text(
          "Total: " + std::to_string(stats->total_draws)
          + "  Visible: " + std::to_string(stats->visible_draws)
        );
        ui.text("Occlusion culled: " + std::to_string(stats->occlusion_culled));
      }
    });
  });

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto* gpu_state = world.try_resource<scene_internal::GpuCullingState>();
    if (!gpu_state || !gpu_state->created) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    auto& hiz_targets = world.ensure_resource<HiZTargets>();
    const auto depth = targets.main_depth;
    if (
      depth == ImageId{} || targets.msaa_color != ImageId{}
      || hiz_targets.levels.size() < kHiZLevels
    ) {
      graph.add_diagnostic(
        depth == ImageId{} ? "hiz_culling skipped: missing scene depth"
                           : "hiz_culling skipped: MSAA or missing Hi-Z levels"
      );
      this->state_->available = false;
      return hierro::Ok();
    }
    this->state_ = std::make_unique<State>();
    for (uint32_t i = 0; i < kHiZLevels; ++i) {
      gpu_state->hiz[i] = hiz_targets.levels[i];
    }

    hiz_targets.prev_levels.clear();
    hiz_targets.prev_passes.clear();
    for (uint32_t i = 0; i < kHiZLevels; ++i) {
      this->state_->hiz_prev[i] = graph.add_color_target_scaled(Format::eR32G32Sfloat, 2u << i);
      graph.set_debug_name(
        this->state_->hiz_prev[i],
        "scene.hiz.prev." + std::to_string(i)
      );
      hiz_targets.prev_levels.push_back(this->state_->hiz_prev[i]);
      graph.export_image(this->state_->hiz_prev[i]);
      gpu_state->hiz_prev[i] = this->state_->hiz_prev[i];
      auto& copy = graph.add_copy_pass(
        "hiz_copy_prev_" + std::to_string(i),
        hiz_targets.levels[i],
        this->state_->hiz_prev[i]
      );
      hiz_targets.prev_passes.push_back(copy.id());
      copy.set_phase(render_phases::kGBuffer);
    }

    gpu_state->hiz_available = true;
    gpu_state->hiz_active = true;
    gpu_state->hiz_history_valid = false;
    gpu_state->hiz_prev_width = 0;
    gpu_state->hiz_prev_height = 0;
    gpu_state->prev_view_proj = glm::mat4(1.f);

    if (auto* phase1 = graph.pass(gpu_state->main_phase1.cull_pass); phase1) {
      for (const auto image : gpu_state->hiz_prev) {
        phase1->read(image);
      }
    }
    if (auto* reset = graph.pass(gpu_state->main_phase2.reset_pass); reset) {
      reset->set_enabled(true);
    }
    if (auto* phase2 = graph.pass(gpu_state->main_phase2.cull_pass); phase2) {
      phase2->set_enabled(true);
      for (const auto image : gpu_state->hiz) {
        phase2->read(image);
      }
      for (const auto id : hiz_targets.passes) {
        if (auto* level = graph.pass(id); level) {
          phase2->after(*level);
        }
      }
    }

    auto* main_phase2 = graph.pass(targets.main_phase2_pass);
    auto* phase2_cull = graph.pass(gpu_state->main_phase2.cull_pass);
    if (main_phase2) {
      if (targets.hdr_color != ImageId{} && targets.hdr_color != ImageId::swapchain()) {
        graph.export_image(targets.hdr_color);
      }
      main_phase2->set_enabled(true);
      main_phase2->read_buffer(
        gpu_state->main_phase2.commands_id,
        gpu_state->main_phase2.counts_id
      );
      if (phase2_cull) {
        main_phase2->after(*phase2_cull);
      }
      for (const auto image : gpu_state->hiz) {
        main_phase2->read(image);
      }
      for (const auto id : hiz_targets.passes) {
        if (auto* level = graph.pass(id); level) {
          main_phase2->after(*level);
        }
      }
      if (auto* skybox = graph.pass(targets.skybox_pass); skybox && !hiz_targets.passes.empty()) {
        if (auto* hiz0 = graph.pass(hiz_targets.passes[0]); hiz0) {
          skybox->after(*hiz0);
        }
      }
      const auto* gbuffer = world.try_resource<GbufferTargets>();
      auto* lighting = gbuffer ? graph.pass(gbuffer->deferred_lighting_pass) : nullptr;
      if (lighting) {
        lighting->after(*main_phase2);
      }
    }
    this->state_->available = true;
    return hierro::Ok();
  })
    .in_set<render_startup_sets::PostMain>()
    .after<HiZPlugin>();

  app
    .add_system(Stage::RenderExtract, [](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      auto* targets = world.try_resource<HiZTargets>();
      if (!render || !targets) {
        return hierro::Ok();
      }
      const auto* culling = world.try_resource<scene_internal::GpuCullingState>();
      const bool enabled = culling && culling->created && culling->hiz_active;
      auto& graph = render->graph();
      for (const auto id : targets->prev_passes) {
        if (auto* pass = graph.pass(id); pass) {
          pass->set_enabled(enabled);
        }
      }
      return hierro::Ok();
    })
    .after<ExtractCullingSet>();
  return hierro::Ok();
}

} // namespace hierro
