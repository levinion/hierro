#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) GtaoUbo {
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 inv_view { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 params0 { 0.65f, 1.f, 1.25f, 0.75f };
    glm::vec4 params1 { 3.f, 4.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(GtaoUbo) == 368);

  struct GtaoPush {
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(GtaoPush) == 24);

  struct GtaoBlurPush {
    uint32_t raw_tex = UINT32_MAX;
    uint32_t raw_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(GtaoBlurPush) == 32);

  GtaoUbo make_ubo(
    World& world,
    const AmbientOcclusion& settings,
    uint64_t frame_index,
    Extent2D extent
  ) {
    const auto& camera = world.resource<FrameCamera>();
    GtaoUbo ubo;
    ubo.view = camera.view;
    ubo.proj = camera.proj;
    ubo.inv_view = glm::inverse(camera.view);
    ubo.view_proj = camera.proj * camera.view;
    ubo.inv_view_proj = glm::inverse(ubo.view_proj);
    ubo.params0 = glm::vec4(
      std::max(settings.radius, 0.01f),
      std::max(settings.intensity, 0.f),
      std::max(settings.power, 0.01f),
      std::clamp(settings.falloff, 0.f, 1.f)
    );
    ubo.params1 = glm::vec4(
      float(std::clamp(settings.slice_count, 1u, 4u)),
      float(std::clamp(settings.steps_per_slice, 2u, 6u)),
      float(frame_index),
      settings.enabled ? 1.f : 0.f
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

GtaoPlugin::GtaoPlugin(GtaoConfig config) : config_(std::move(config)) {}

std::string_view GtaoPlugin::name() const {
  return "gtao";
}

std::vector<PluginId> GtaoPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status GtaoPlugin::build(App& app) {
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Ambient Occlusion",
      185,
      false,
      [](World& w, DebugUi& ui) {
        const auto camera = scene_internal::find_primary_camera_entity(w);
        if (camera == entt::null) {
          ui.text_muted("No active primary camera.");
          return;
        }
        auto* settings = w.registry().try_get<AmbientOcclusion>(camera);
        bool enabled = settings && settings->enabled;
        if (ui.checkbox("Enabled", enabled)) {
          if (!settings && enabled) {
            settings = &w.registry().emplace<AmbientOcclusion>(camera);
          }
          if (settings) {
            settings->enabled = enabled;
          }
        }
        if (!settings) {
          ui.text_muted("AmbientOcclusion is not attached to the primary camera.");
          return;
        }
        ui.slider_float("Radius", settings->radius, 0.05f, 3.f);
        ui.slider_float("Intensity", settings->intensity, 0.f, 2.f);
        ui.slider_float("Power", settings->power, 0.25f, 4.f);
        ui.slider_float("Falloff", settings->falloff, 0.f, 1.f);
        int slices = static_cast<int>(settings->slice_count);
        if (ui.slider_int("Slices", slices, 1, 4)) {
          settings->slice_count = static_cast<uint32_t>(slices);
        }
        int steps = static_cast<int>(settings->steps_per_slice);
        if (ui.slider_int("Steps / slice", steps, 2, 6)) {
          settings->steps_per_slice = static_cast<uint32_t>(steps);
        }
        ui.checkbox("Bilateral blur", settings->bilateral_blur);
        ui.checkbox("Multi-bounce", settings->multi_bounce);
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
          camera != entt::null ? world.registry().try_get<AmbientOcclusion>(camera) : nullptr;
        const bool enabled = component && component->enabled;
        auto& graph = render->graph();
        if (auto* pass = graph.pass(this->pass_)) {
          pass->set_enabled(enabled);
        }
        if (auto* blur = graph.pass(this->blur_pass_)) {
          blur->set_enabled(enabled);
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
    auto& gtao_targets = world.ensure_resource<GtaoTargets>();
    const auto* gbuffer = world.try_resource<GbufferTargets>();
    const auto depth = targets.main_depth;
    const auto normal = gbuffer ? gbuffer->normal : ImageId{};
    if (depth == ImageId{} || normal == ImageId{}) {
      graph.add_diagnostic("gtao skipped: missing deferred depth or normal G-Buffer");
      return hierro::Ok();
    }
    auto* world_ptr = &world;
    const auto raw = graph.add_color_target_scaled(this->config_.ao_format, 2);
    const auto filtered = graph.add_color_target_scaled(this->config_.ao_format, 2);
    gtao_targets.ao_filtered = filtered;
    graph.set_debug_name(raw, "scene.ao.raw");
    graph.set_debug_name(filtered, "scene.ao.filtered");

    auto& ao = graph.add_pass("gtao");
    ao.set_phase(render_phases::kPreLighting);
    this->pass_ = ao.id();
    ao.read(depth, normal);
    ao.write_color(ColorAttachment { raw, LoadOp::eClear, { 1.f, 1.f, 1.f, 1.f } });
    HIERRO_RETURN_IF_ERROR(ao.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    ao.on_execute(
      [world_ptr, this, depth, normal](RenderContext& ctx) -> hierro::Status {
        const auto camera_entity = scene_internal::find_primary_camera_entity(*world_ptr);
        const auto* settings = camera_entity != entt::null
          ? world_ptr->registry().try_get<AmbientOcclusion>(camera_entity)
          : nullptr;
        if (!settings || !settings->enabled) {
          return hierro::Ok();
        }
        HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        HIERRO_ASSIGN_OR_RETURN(auto normal_image, ctx.sampled(normal));
        const auto ubo =
          make_ubo(*world_ptr, *settings, this->frame_index_, ctx.extent());
        HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          GtaoPush {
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

    auto& blur = graph.add_pass("gtao_blur");
    blur.set_phase(render_phases::kPreLighting);
    this->blur_pass_ = blur.id();
    blur.after(ao);
    blur.read(raw, depth, normal);
    blur.write_color(ColorAttachment { filtered, LoadOp::eClear, { 1.f, 1.f, 1.f, 1.f } });
    HIERRO_RETURN_IF_ERROR(blur.attach_pipeline(
      this->config_.blur_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    blur.on_execute(
      [world_ptr, this, raw, depth, normal](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto camera_entity = scene_internal::find_primary_camera_entity(*world_ptr);
        const auto* settings = camera_entity != entt::null
          ? world_ptr->registry().try_get<AmbientOcclusion>(camera_entity)
          : nullptr;
        if (!settings || !settings->enabled) {
          return hierro::Ok();
        }
        HIERRO_ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
        HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
        HIERRO_ASSIGN_OR_RETURN(auto normal_image, ctx.sampled(normal));
        auto ubo =
          make_ubo(*world_ptr, *settings, this->frame_index_, ctx.extent());
        ubo.params0.w = settings->bilateral_blur ? 1.f : 0.f;
        HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          GtaoBlurPush {
            raw_image.image,
            raw_image.sampler,
            depth_image.image,
            depth_image.sampler,
            normal_image.image,
            normal_image.sampler,
            ubo_address,
          }
        );
        ctx.draw(3);
        return hierro::Ok();
      }
    );

    ao.set_enabled(false);
    blur.set_enabled(false);

    auto* lighting = gbuffer ? graph.pass(gbuffer->deferred_lighting_pass) : nullptr;
    if (lighting) {
      lighting->read(filtered);
    } else {
      graph.add_diagnostic("gtao skipped: deferred_lighting pass not found");
    }
    return hierro::Ok();
  })
    .in_set<render_startup_sets::PostMain>()
    .in_set<GtaoPlugin>();
  return hierro::Ok();
}

} // namespace hierro
