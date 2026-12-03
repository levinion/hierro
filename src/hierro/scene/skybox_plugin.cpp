#include "hierro/scene/skybox_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_render_resources.hpp"
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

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

    const auto msaa_color = graph.find_image("scene.msaa_color");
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
      const auto& frame = world_ptr->resource<FrameSceneData>();
      if (!frame.environment.draw_skybox) {
        return hierro::Ok();
      }
      detail::SceneSkyUbo ubo;
      ubo.inv_view_proj = glm::inverse(frame.proj_unjittered * frame.view);
      ubo.camera_pos = glm::vec4(frame.camera_pos, apply_tonemap ? 1.f : 0.f);
      ubo.sky_zenith = glm::vec4(frame.environment.sky_zenith, 0.f);
      ubo.sky_horizon = glm::vec4(frame.environment.sky_horizon, 0.f);
      ubo.ground_color = glm::vec4(frame.environment.ground_color, 0.f);
      const glm::vec4 sun_direction = detail::normalized_light_direction(frame.light_dir);
      ubo.sun_dir = glm::vec4(-sun_direction.x, -sun_direction.y, -sun_direction.z, 0.f);
      ubo.sun_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(detail::SceneSkyPush { ubo_address });
      ctx.draw(3);
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
