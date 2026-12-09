#include "hierro/scene/post/sss_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) SssUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 light_dir { 0.f, 1.f, 0.f, 4.f };
    glm::vec4 params0 { 0.15f, 0.015f, 1.f, 0.08f };
    glm::vec4 params1 { 32.f, 0.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(SssUbo) == 272);

  struct SssPush {
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SssPush) == 24);

  SssUbo make_ubo(World& world, const ScreenSpaceShadows& settings, uint64_t frame_index) {
    const auto& camera = world.resource<FrameCamera>();
    const auto& lights = world.resource<FrameLights>();
    const auto extent = world.resource<RenderDevice>().get_renderer().get_extent();
    const glm::vec4 light_direction =
      scene_internal::normalized_light_direction(lights.directional_dir);
    SssUbo ubo;
    ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
    ubo.view_proj = camera.proj * camera.view;
    ubo.view = camera.view;
    ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
    ubo.light_dir = glm::vec4(
      -light_direction.x,
      -light_direction.y,
      -light_direction.z,
      std::max(settings.max_distance, 0.01f)
    );
    ubo.params0 = glm::vec4(
      std::max(settings.thickness, 0.001f),
      std::max(settings.normal_bias, 0.f),
      std::clamp(settings.intensity, 0.f, 1.f),
      std::clamp(settings.edge_fade, 0.f, 0.5f)
    );
    ubo.params1 = glm::vec4(
      float(std::clamp(settings.max_steps, 16u, 64u)),
      float(frame_index),
      settings.enabled ? 1.f : 0.f,
      settings.debug_view ? 1.f : 0.f
    );
    ubo.screen = glm::vec4(
      1.f / float(std::max(extent.width, 1u)),
      1.f / float(std::max(extent.height, 1u)),
      camera.near_plane,
      camera.far_plane
    );
    return ubo;
  }
} // namespace

ScreenSpaceShadowsPlugin::ScreenSpaceShadowsPlugin(SssConfig config) : config_(std::move(config)) {}

std::string_view ScreenSpaceShadowsPlugin::name() const {
  return "screen_space_shadows";
}

std::optional<std::string_view> ScreenSpaceShadowsPlugin::slot() const {
  return "screen_space_shadows";
}

std::vector<PluginId> ScreenSpaceShadowsPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> ScreenSpaceShadowsPlugin::after_slots() const {
  return { "main_renderer", "ao" };
}

hierro::Status ScreenSpaceShadowsPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Screen-Space Shadows",
      186,
      false,
      [](World& w, DebugUi& ui) {
        const auto camera = scene_internal::find_primary_camera_entity(w);
        if (camera == entt::null) {
          ui.text_muted("No active primary camera.");
          return;
        }
        auto* settings = w.registry().try_get<ScreenSpaceShadows>(camera);
        bool enabled = settings && settings->enabled;
        if (ui.checkbox("Enabled", enabled)) {
          if (!settings && enabled) {
            settings = &w.registry().emplace<ScreenSpaceShadows>(camera);
          }
          if (settings) {
            settings->enabled = enabled;
          }
        }
        if (!settings) {
          ui.text_muted("ScreenSpaceShadows is not attached to the primary camera.");
          return;
        }
        ui.slider_float("Max distance", settings->max_distance, 0.1f, 20.f);
        int steps = static_cast<int>(settings->max_steps);
        if (ui.slider_int("Max steps", steps, 16, 64)) {
          settings->max_steps = static_cast<uint32_t>(steps);
        }
        ui.slider_float("Thickness", settings->thickness, 0.01f, 1.f);
        ui.slider_float("Normal bias", settings->normal_bias, 0.f, 0.1f);
        ui.slider_float("Intensity", settings->intensity, 0.f, 1.f);
        ui.slider_float("Edge fade", settings->edge_fade, 0.f, 0.3f);
        ui.checkbox("Debug view", settings->debug_view);
      }
    );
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
        const auto* component = camera != entt::null
          ? world.registry().try_get<ScreenSpaceShadows>(camera)
          : nullptr;
        if (auto* pass = render->graph().find_pass("screen_space_shadows")) {
          pass->set_enabled(component && component->enabled);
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
    const auto depth = graph.find_image(this->config_.depth_input_name);
    const auto normal = graph.find_image(this->config_.normal_input_name);
    if (!depth || !normal) {
      graph.add_diagnostic("screen-space shadows skipped: missing deferred depth or normal");
      return hierro::Ok();
    }
    auto* world_ptr = &world;
    const auto output = graph.add_color_target(this->config_.shadow_format);
    graph.bind_image(this->config_.output_name, output);

    auto& pass = graph.add_pass("screen_space_shadows");
    pass.read(*depth, *normal);
    pass.write_color(ColorAttachment { output, LoadOp::eClear, { 1.f, 1.f, 1.f, 1.f } });
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    pass.on_execute(
      [world_ptr, this, depth = *depth, normal = *normal](RenderContext& ctx) -> hierro::Status {
        const auto camera_entity = scene_internal::find_primary_camera_entity(*world_ptr);
        const auto* settings = camera_entity != entt::null
          ? world_ptr->registry().try_get<ScreenSpaceShadows>(camera_entity)
          : nullptr;
        if (!settings || !settings->enabled) {
          return hierro::Ok();
        }
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        ASSIGN_OR_RETURN(auto normal_image, ctx.sampled(normal));
        const auto ubo = make_ubo(*world_ptr, *settings, this->frame_index_);
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          SssPush {
            depth_image.image,
            depth_image.sampler,
            normal_image.image,
            normal_image.sampler,
            ubo_address,
          }
        );
        ctx.draw(3);
        ++this->frame_index_;
        return hierro::Ok();
      }
    );
    pass.set_enabled(false);

    if (auto* lighting = graph.find_pass("deferred_lighting"); lighting) {
      lighting->read(output);
      lighting->after(pass);
    } else {
      graph.add_diagnostic("screen-space shadows skipped: deferred_lighting pass not found");
    }
    // The sky pass eLoads depth; keep it after the depth-based shadow pass so
    // that attachment write/read hazards cannot close back into lighting.
    if (auto* skybox = graph.find_pass("mesh_skybox"); skybox) {
      skybox->after(pass);
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
