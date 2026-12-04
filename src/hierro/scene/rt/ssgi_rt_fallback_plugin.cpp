#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) RtFallbackUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 40.f, 0.f, 1.f, 0.f };
    glm::vec4 params1 { 1.f, 0.f, 0.f, 1.f };
    glm::vec4 sun_dir { 0.f, -1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    glm::vec4 sky_zenith { 0.f };
    glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(RtFallbackUbo) == 272);

  struct RtFallbackPush {
    GpuAddress instances = 0;
    GpuAddress tlas_nodes = 0;
    GpuAddress tlas_instance_indices = 0;
    uint32_t tlas_descriptor = UINT32_MAX;
    uint32_t instance_count = 0;
    uint32_t raw_tex = UINT32_MAX;
    uint32_t raw_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t output_image = UINT32_MAX;
    uint32_t pad0 = 0;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(RtFallbackPush) == 72);
} // namespace

SsgiRtFallbackPlugin::SsgiRtFallbackPlugin(SsgiRtFallbackConfig config) :
  config_(std::move(config)) {}

std::string_view SsgiRtFallbackPlugin::name() const {
  return "ssgi_rt_fallback";
}

std::optional<std::string_view> SsgiRtFallbackPlugin::slot() const {
  return "ssgi_fallback";
}

std::vector<PluginId> SsgiRtFallbackPlugin::requires_plugins() const {
  return {
    plugin_id<RenderPlugin>(),
    plugin_id<ScenePlugin>(),
    plugin_id<RayTracingScenePlugin>(),
    plugin_id<SsgiPlugin>(),
  };
}

hierro::Status SsgiRtFallbackPlugin::build(App& app) {
  app.world().ensure_resource<SsgiRtFallbackSettings>();
  if (
    auto* render = app.world().try_resource<RenderDevice>();
    render && !render->get_renderer().ray_query_enabled()
  ) {
    app.world().resource<SsgiRtFallbackSettings>().trace_shadows = false;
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
        const auto raw = graph.find_image("scene.ssgi.raw");
        const auto hiz = graph.find_image("scene.hiz.1");
        const auto hiz_fallback = graph.find_image("scene.hiz.0");
        if (!raw || (!hiz && !hiz_fallback)) {
          return hierro::Ok();
        }
        const ImageId hiz_input = hiz ? *hiz : *hiz_fallback;
        const auto normal = graph.find_image("scene.g_normal");
        const auto merged = graph.add_storage_target_scaled(Format::eR16G16B16A16F, 4);
        graph.bind_image("scene.ssgi.raw", merged);

        auto& pass = graph.add_pass("ssgi_rt_fallback");
        pass.read(*raw, hiz_input);
        if (normal) {
          pass.read(*normal);
        }
        pass.write(merged);
        RETURN_IF_ERROR(pass.attach_compute_pipeline(this->config_.sw_shader_path));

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
          [this, world_ptr, raw = *raw, hiz = hiz_input, normal, merged, hardware_pipeline](
            RenderContext& ctx
          ) -> hierro::Status {
            auto* data = world_ptr->try_resource<SceneRayTracingData>();
            auto* settings = world_ptr->try_resource<SsgiRtFallbackSettings>();
            if (!data || !settings) {
              return hierro::Ok();
            }
            if (!this->shadow_default_applied_) {
              settings->trace_shadows = data->active_backend == RayTraceBackend::Hardware;
              this->shadow_default_applied_ = true;
            }
            if (data->active_backend == RayTraceBackend::Hardware && hardware_pipeline) {
              RETURN_IF_ERROR(ctx.bind_pipeline(hardware_pipeline));
            }
            const auto& camera = world_ptr->resource<FrameCamera>();
            const auto& lights = world_ptr->resource<FrameLights>();
            const auto& environment = world_ptr->resource<Environment>();
            const auto* time = world_ptr->try_resource<Time>();

            ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
            ASSIGN_OR_RETURN(auto hiz_image, ctx.sampled(hiz));
            SampledImage normal_image {};
            if (normal) {
              ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
            }
            ASSIGN_OR_RETURN(auto output_image, ctx.storage(merged));
            const auto extent = ctx.extent();
            const glm::vec3 sun =
              -scene_internal::normalized_light_direction(lights.directional_dir);
            RtFallbackUbo ubo;
            ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
            ubo.view_proj = camera.proj * camera.view;
            ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
            ubo.params0 = glm::vec4(
              settings->max_distance,
              float(time ? time->frame_count : 0u),
              settings->enabled ? 1.f : 0.f,
              settings->debug_mask ? 1.f : 0.f
            );
            ubo.params1 =
              glm::vec4(settings->trace_shadows ? 1.f : 0.f, normal ? 1.f : 0.f, 0.f, 1.f);
            ubo.sun_dir = glm::vec4(sun, 0.f);
            ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
            ubo.sky_zenith = glm::vec4(environment.sky_zenith, 0.f);
            ubo.sky_horizon = glm::vec4(environment.sky_horizon, 0.f);
            ubo.ground_color = glm::vec4(environment.ground_color, 0.f);
            ubo.screen = glm::vec4(
              1.f / float(std::max(extent.width, 1u)),
              1.f / float(std::max(extent.height, 1u)),
              camera.near_plane,
              camera.far_plane
            );
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(
              RtFallbackPush {
                data->instances_buffer,
                data->tlas_nodes,
                data->tlas_instance_indices,
                data->tlas_descriptor,
                data->instance_count,
                raw_image.image,
                raw_image.sampler,
                hiz_image.image,
                hiz_image.sampler,
                normal_image.image,
                normal_image.sampler,
                output_image,
                0,
                ubo_address,
              }
            );
            return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
          }
        );
        return hierro::Ok();
      }
    )
    .in_set<SsgiFallbackSet>()
    .after<SsgiTraceSet>()
    .before<SsgiResolveSet>();
  return hierro::Ok();
}

} // namespace hierro
