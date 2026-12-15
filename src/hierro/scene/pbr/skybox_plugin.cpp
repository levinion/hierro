#include "hierro/scene/pbr/skybox_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/pbr_draw_helpers.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

SkyboxPlugin::SkyboxPlugin(SkyboxConfig config) : config_(std::move(config)) {}

std::string_view SkyboxPlugin::name() const {
  return "skybox";
}

std::vector<PluginId> SkyboxPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status SkyboxPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Skybox", 128, false, [](World& w, DebugUi& ui) {
      const auto camera = scene_internal::find_primary_camera_entity(w);
      if (camera == entt::null) {
        ui.text_muted("No active primary camera.");
        return;
      }
      auto* settings = w.registry().try_get<Skybox>(camera);
      bool enabled = settings && settings->enabled;
      if (ui.checkbox("Enabled", enabled)) {
        if (!settings && enabled) {
          settings = &w.registry().emplace<Skybox>(camera);
        }
        if (settings) {
          settings->enabled = enabled;
        }
      }
      if (!settings) {
        ui.text_muted("Skybox is not attached to the primary camera.");
        return;
      }
      ui.checkbox("Sun disk", settings->sun_disk);
      ui.slider_float("Sky intensity", settings->intensity, 0.f, 2.f);
      ui.slider_float("Sun intensity", settings->sun_intensity, 0.f, 4.f);
    });
  });
  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        const auto camera = scene_internal::find_primary_camera_entity(world);
        const auto* skybox =
          camera != entt::null ? world.registry().try_get<Skybox>(camera) : nullptr;
        const auto& targets = world.ensure_resource<SceneTargets>();
        if (auto* pass = render->graph().pass(targets.skybox_pass); pass) {
          pass->set_enabled(skybox && skybox->enabled);
        }
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    const auto color_target = targets.hdr_color;
    if (color_target == INVALID_IMAGE_ID) {
      return hierro::Ok();
    }
    const auto depth_target = targets.main_depth;
    const bool apply_tonemap = color_target == SWAPCHAIN_ID;
    auto* world_ptr = &world;

    const auto msaa_color = targets.msaa_color;
    auto& skybox = graph.add_pass("mesh_skybox");
    skybox.set_phase(render_phases::kSkybox);
    targets.skybox_pass = skybox.id();
    if (msaa_color != INVALID_IMAGE_ID) {
      skybox.write_color(ColorAttachment { msaa_color, LoadOp::eLoad, {}, color_target });
    } else {
      skybox.write_color(ColorAttachment { color_target, LoadOp::eLoad, {} });
    }
    if (depth_target != INVALID_IMAGE_ID) {
      skybox.write_depth(DepthAttachment { depth_target, LoadOp::eLoad, 1.f, 0 });
    }
    GraphicsPipelineState state {
      .cull_mode = CullMode::eNone,
      .depth_compare = CompareOp::eLessOrEqual,
      .depth_test = depth_target != INVALID_IMAGE_ID,
      .depth_write = false,
      .samples = msaa_color != INVALID_IMAGE_ID ? graph.image_samples(msaa_color) : SampleCount::e1,
    };
    HIERRO_RETURN_IF_ERROR(skybox.attach_pipeline(this->config_.shader_path, state));
    skybox.on_execute([world_ptr, apply_tonemap](RenderContext& ctx) -> hierro::Status {
      return scene_internal::draw_skybox(
        ctx,
        *world_ptr,
        world_ptr->resource<FrameCamera>(),
        apply_tonemap
      );
    });
    skybox.set_enabled(false);
    return hierro::Ok();
  }).in_set<render_startup_sets::PostMain>();
  return hierro::Ok();
}

} // namespace hierro
