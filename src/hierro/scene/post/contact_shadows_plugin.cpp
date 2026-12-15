#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) ContactShadowsUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 light_dir { 0.f, 1.f, 0.f, 4.f };
    glm::vec4 params0 { 0.15f, 0.015f, 1.f, 0.08f };
    glm::vec4 params1 { 32.f, 0.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(ContactShadowsUbo) == 272);

  struct ContactShadowsPush {
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(ContactShadowsPush) == 24);

  ContactShadowsUbo make_ubo(World& world, const ContactShadows& settings, uint64_t frame_index) {
    const auto& camera = world.resource<FrameCamera>();
    const auto& lights = world.resource<FrameLights>();
    const auto extent = world.resource<RenderDevice>().get_renderer().get_extent();
    const glm::vec4 light_direction =
      scene_internal::normalized_light_direction(lights.directional_dir);
    ContactShadowsUbo ubo;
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

ContactShadowsPlugin::ContactShadowsPlugin(ContactShadowsConfig config) :
  config_(std::move(config)) {}

std::string_view ContactShadowsPlugin::name() const {
  return "contact_shadows";
}

std::vector<PluginId> ContactShadowsPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status ContactShadowsPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Contact Shadows",
      186,
      false,
      [](World& w, DebugUi& ui) {
        const auto camera = scene_internal::find_primary_camera_entity(w);
        if (camera == entt::null) {
          ui.text_muted("No active primary camera.");
          return;
        }
        auto* settings = w.registry().try_get<ContactShadows>(camera);
        bool enabled = settings && settings->enabled;
        if (ui.checkbox("Enabled", enabled)) {
          if (!settings && enabled) {
            settings = &w.registry().emplace<ContactShadows>(camera);
          }
          if (settings) {
            settings->enabled = enabled;
          }
        }
        if (!settings) {
          ui.text_muted("ContactShadows is not attached to the primary camera.");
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
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        const auto camera = scene_internal::find_primary_camera_entity(world);
        const auto* component =
          camera != entt::null ? world.registry().try_get<ContactShadows>(camera) : nullptr;
        if (auto* pass = render->graph().pass(this->pass_)) {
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
    const auto& targets = world.ensure_resource<SceneTargets>();
    auto& shadow_targets = world.ensure_resource<ContactShadowTargets>();
    const auto* gbuffer = world.try_resource<GbufferTargets>();
    const auto depth = targets.main_depth;
    const auto normal = gbuffer ? gbuffer->normal : ImageId{};
    if (depth == ImageId{} || normal == ImageId{}) {
      graph.add_diagnostic("contact shadows skipped: missing deferred depth or normal");
      return hierro::Ok();
    }
    auto* world_ptr = &world;
    const auto output = graph.add_color_target(this->config_.shadow_format);
    shadow_targets.contact_shadow = output;
    graph.set_debug_name(output, "scene.contact_shadows");

    auto& pass = graph.add_pass("contact_shadows");
    pass.set_phase(render_phases::kPreLighting);
    this->pass_ = pass.id();
    pass.read(depth, normal);
    pass.write_color(ColorAttachment { output, LoadOp::eClear, { 1.f, 1.f, 1.f, 1.f } });
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    pass.on_execute(
      [world_ptr, this, depth, normal](RenderContext& ctx) -> hierro::Status {
        const auto camera_entity = scene_internal::find_primary_camera_entity(*world_ptr);
        const auto* settings = camera_entity != entt::null
          ? world_ptr->registry().try_get<ContactShadows>(camera_entity)
          : nullptr;
        if (!settings || !settings->enabled) {
          return hierro::Ok();
        }
        HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        HIERRO_ASSIGN_OR_RETURN(auto normal_image, ctx.sampled(normal));
        const auto ubo = make_ubo(*world_ptr, *settings, this->frame_index_);
        HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          ContactShadowsPush {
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

    auto* lighting = gbuffer ? graph.pass(gbuffer->deferred_lighting_pass) : nullptr;
    if (lighting) {
      lighting->read(output);
    } else {
      graph.add_diagnostic("contact shadows skipped: deferred_lighting pass not found");
    }
    return hierro::Ok();
  })
    .in_set<render_startup_sets::ScreenSpace>()
    .after<GtaoPlugin>();
  return hierro::Ok();
}

} // namespace hierro
