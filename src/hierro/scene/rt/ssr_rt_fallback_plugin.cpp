#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/rt/rt_fallback_pass.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

SsrRtFallbackPlugin::SsrRtFallbackPlugin(SsrRtFallbackConfig config) : config_(std::move(config)) {}

std::string_view SsrRtFallbackPlugin::name() const {
  return "ssr_rt_fallback";
}

std::optional<std::string_view> SsrRtFallbackPlugin::slot() const {
  return "ssr_fallback";
}

std::vector<PluginId> SsrRtFallbackPlugin::requires_plugins() const {
  return {
    plugin_id<RenderPlugin>(),
    plugin_id<ScenePlugin>(),
    plugin_id<RayTracingScenePlugin>(),
    plugin_id<SsrPlugin>(),
  };
}

hierro::Status SsrRtFallbackPlugin::build(App& app) {
  app.world().ensure_resource<SsrRtFallbackSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "SSR RT Fallback",
      181,
      false,
      [](World& w, DebugUi& ui) {
        auto* settings = w.try_resource<SsrRtFallbackSettings>();
        if (!settings) {
          return;
        }
        ui.checkbox("Enabled", settings->enabled);
        ui.checkbox("Trace shadows", settings->trace_shadows);
        ui.slider_float("Max distance", settings->max_distance, 1.f, 150.f);
        int steps = static_cast<int>(settings->max_steps);
        if (ui.slider_int("Max steps", steps, 4, 128)) {
          settings->max_steps = static_cast<uint32_t>(steps);
        }
        ui.checkbox("Debug mask", settings->debug_mask);
      }
    );
  });
  if (
    auto* render = app.world().try_resource<RenderDevice>();
    render && !render->get_renderer().ray_query_enabled()
  ) {
    app.world().resource<SsrRtFallbackSettings>().trace_shadows = false;
  }
  app
    .add_system(
      Stage::Startup,
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        auto& graph = render->graph();
        const auto raw = graph.find_image(std::string(graph_slots::kSsrRaw));
        const auto hiz = graph.find_image(std::string(graph_slots::kHiZ0));
        if (!raw || !hiz) {
          std::string reason = "ssr_rt_fallback skipped:";
          if (!raw) {
            reason += std::string(" missing ") + std::string(graph_slots::kSsrRaw);
          }
          if (!hiz) {
            reason += std::string(" missing ") + std::string(graph_slots::kHiZ0);
          }
          graph.add_diagnostic(std::move(reason));
          return hierro::Ok();
        }
        const auto normal = graph.find_image(std::string(graph_slots::kGBufferNormal));
        const auto merged = graph.add_storage_target_scaled(Format::eR16G16B16A16F, 2);
        graph.bind_image(std::string(graph_slots::kSsrRaw), merged);

        auto& pass = graph.add_pass("ssr_rt_fallback");
        pass.set_phase(render_phases::kPostLighting);
        pass.read(*raw, *hiz);
        if (normal) {
          pass.read(*normal);
        }
        pass.write(merged);
        HIERRO_RETURN_IF_ERROR(pass.attach_compute_pipeline(this->config_.sw_shader_path));

        Pipeline* hardware_pipeline = nullptr;
        if (
          render->get_renderer().ray_query_enabled()
          && std::filesystem::exists(this->config_.hw_shader_path)
        ) {
          auto created = pass.create_compute_pipeline(this->config_.hw_shader_path);
          if (created) {
            hardware_pipeline = *created;
          }
        }

        auto* world_ptr = &world;
        pass.on_execute(
          [this, world_ptr, raw = *raw, hiz = *hiz, normal, merged, hardware_pipeline](
            RenderContext& ctx
          ) -> hierro::Status {
            auto* data = world_ptr->try_resource<SceneRayTracingData>();
            auto* settings = world_ptr->try_resource<SsrRtFallbackSettings>();
            if (!data || !settings) {
              return hierro::Ok();
            }
            if (!this->shadow_default_applied_) {
              settings->trace_shadows = data->active_backend == RayTraceBackend::Hardware;
              this->shadow_default_applied_ = true;
            }
            if (data->active_backend == RayTraceBackend::Hardware && hardware_pipeline) {
              HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(hardware_pipeline));
            }
            const auto& camera = world_ptr->resource<FrameCamera>();
            const auto& lights = world_ptr->resource<FrameLights>();
            const auto& environment = world_ptr->resource<Environment>();
            const auto& environment_map = world_ptr->resource<FrameEnvironmentMap>();
            const auto* ssr_settings = camera.entity != entt::null
              ? world_ptr->registry().try_get<ScreenSpaceReflections>(camera.entity)
              : nullptr;
            const auto* time = world_ptr->try_resource<Time>();
            const auto ubo = scene_internal::make_rt_fallback_ubo(
              ctx,
              camera,
              lights,
              environment,
              environment_map,
              time ? time->frame_count : 0u,
              glm::vec4(
                settings->max_distance,
                float(time ? time->frame_count : 0u),
                settings->enabled ? 1.f : 0.f,
                settings->debug_mask ? 1.f : 0.f
              ),
              glm::vec4(
                settings->trace_shadows ? 1.f : 0.f,
                normal ? 1.f : 0.f,
                ssr_settings ? ssr_settings->max_roughness : 0.65f,
                0.f
              ),
              settings->max_steps
            );
            return scene_internal::dispatch_rt_fallback(ctx, ubo, *data, raw, hiz, normal, merged);
          }
        );
        return hierro::Ok();
      }
    )
    .in_set<SsrFallbackSet>()
    .after<SsrTraceSet>()
    .before<SsrResolveSet>();
  return hierro::Ok();
}

} // namespace hierro
