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
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) SceneSkyUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
  };

  static_assert(sizeof(SceneSkyUbo) == 160);

  struct SceneSkyPush {
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SceneSkyPush) == 8);

} // namespace

SkyboxPlugin::SkyboxPlugin(SkyboxConfig config) : config_(std::move(config)) {}

std::string_view SkyboxPlugin::name() const {
  return "skybox";
}

std::optional<std::string_view> SkyboxPlugin::slot() const {
  return "skybox";
}

std::vector<PluginId> SkyboxPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> SkyboxPlugin::after_slots() const {
  return { "main_renderer" };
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
        const auto* skybox = camera != entt::null
          ? world.registry().try_get<Skybox>(camera)
          : nullptr;
        if (auto* pass = render->graph().find_pass("mesh_skybox"); pass) {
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
    const auto color_target = graph.find_image(this->config_.color_target_name);
    if (!color_target) {
      return hierro::Ok();
    }
    const auto depth_target = graph.find_image(this->config_.depth_target_name);
    const bool apply_tonemap = *color_target == SWAPCHAIN_ID;
    auto* world_ptr = &world;

    const auto msaa_color = graph.find_image(std::string(graph_slots::kMsaaColor));
    auto& skybox = graph.add_pass("mesh_skybox");
    if (msaa_color) {
      skybox.write_color(ColorAttachment { *msaa_color, LoadOp::eLoad, {}, *color_target });
    } else {
      skybox.write_color(ColorAttachment { *color_target, LoadOp::eLoad, {} });
    }
    if (depth_target) {
      skybox.write_depth(DepthAttachment { *depth_target, LoadOp::eLoad, 1.f, 0 });
    }
    GraphicsPipelineState state {
      .cull_mode = CullMode::eNone,
      .depth_compare = CompareOp::eLessOrEqual,
      .depth_test = depth_target.has_value(),
      .depth_write = false,
      .samples = msaa_color ? graph.image_samples(*msaa_color) : SampleCount::e1,
    };
    RETURN_IF_ERROR(skybox.attach_pipeline(this->config_.shader_path, state));
    skybox.on_execute([world_ptr, apply_tonemap](RenderContext& ctx) -> hierro::Status {
      const auto camera_entity = scene_internal::find_primary_camera_entity(*world_ptr);
      const auto* settings = camera_entity != entt::null
        ? world_ptr->registry().try_get<Skybox>(camera_entity)
        : nullptr;
      if (!settings || !settings->enabled) {
        return hierro::Ok();
      }
      const auto& camera = world_ptr->resource<FrameCamera>();
      const auto& lights = world_ptr->resource<FrameLights>();
      const auto& environment = world_ptr->resource<Environment>();
      SceneSkyUbo ubo;
      ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
      ubo.camera_pos = glm::vec4(camera.camera_pos, apply_tonemap ? 1.f : 0.f);
      const float intensity = std::max(settings->intensity, 0.f);
      ubo.sky_zenith = glm::vec4(environment.sky_zenith * intensity, 0.f);
      ubo.sky_horizon = glm::vec4(environment.sky_horizon * intensity, 0.f);
      ubo.ground_color = glm::vec4(environment.ground_color * intensity, 0.f);
      const glm::vec4 sun_direction =
        scene_internal::normalized_light_direction(lights.directional_dir);
      ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
      const float sun_intensity =
        settings->sun_disk ? std::max(settings->sun_intensity, 0.f) : 0.f;
      ubo.sun_color = glm::vec4(
        lights.directional_color * lights.directional_intensity * sun_intensity,
        1.f
      );
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(SceneSkyPush { ubo_address });
      ctx.draw(3);
      return hierro::Ok();
    });
    skybox.set_enabled(false);
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
