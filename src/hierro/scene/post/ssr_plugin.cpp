#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) SsrTraceUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 25.f, 0.5f, 0.65f, 0.f };
    glm::vec4 params1 { 0.f, 16.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(SsrTraceUbo) == 192);

  struct SsrTracePush {
    uint32_t color_tex = UINT32_MAX;
    uint32_t color_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t hiz_tex = UINT32_MAX;
    uint32_t hiz_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SsrTracePush) == 40);

  struct alignas(16) SsrDenoiseUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 prev_view_proj { 1.f };
    glm::vec4 params0 { 0.12f, 0.f, 0.f, 0.f };
    glm::vec4 params1 { 1.f / 800.f, 1.f / 600.f, 1.f / 400.f, 1.f / 300.f };
  };

  static_assert(sizeof(SsrDenoiseUbo) == 160);

  struct SsrDenoisePush {
    uint32_t raw_tex = UINT32_MAX;
    uint32_t raw_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t history_tex = UINT32_MAX;
    uint32_t history_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SsrDenoisePush) == 40);

  struct alignas(16) SsrCompositeUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 1.f, 0.65f, 0.f, 0.f };
    glm::vec4 params1 { 0.f, 0.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.f, 0.f };
  };

  static_assert(sizeof(SsrCompositeUbo) == 128);

  struct SsrCompositePush {
    uint32_t color_tex = UINT32_MAX;
    uint32_t color_samp = UINT32_MAX;
    uint32_t reflection_tex = UINT32_MAX;
    uint32_t reflection_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(SsrCompositePush) == 48);
} // namespace

struct SsrPlugin::State {
  bool active = false;
  Extent2D extent {};
  glm::mat4 prev_view_proj { 1.f };
  uint64_t frame_index = 0;
};

SsrPlugin::SsrPlugin(SsrConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

SsrPlugin::~SsrPlugin() = default;

std::string_view SsrPlugin::name() const {
  return "ssr";
}

std::optional<std::string_view> SsrPlugin::slot() const {
  return "ssr";
}

std::vector<PluginId> SsrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>(), plugin_id<HiZPlugin>() };
}

std::vector<std::string_view> SsrPlugin::after_slots() const {
  return { "main_renderer", "skybox", "hiz" };
}

hierro::Status SsrPlugin::build(App& app) {
  app.world().ensure_resource<SsrSettings>();
  app
    .add_system(
      Stage::Startup,
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        auto& graph = render->graph();
        const auto input = graph.find_image(this->config_.input_color_name);
        const auto depth = graph.find_image(this->config_.depth_input_name);
        const auto hiz = graph.find_image(this->config_.hiz_input_name);
        if (
          !input || !depth || !hiz || *input == SWAPCHAIN_ID
          || graph.find_image("scene.msaa_color").has_value()
        ) {
          return hierro::Ok();
        }
        const auto normal = graph.find_image(this->config_.normal_input_name);
        auto* world_ptr = &world;

        const auto raw = graph.add_color_target_scaled(this->config_.color_format, 2);
        graph.bind_image("scene.ssr.raw", raw);
        auto& trace = graph.add_pass("ssr_trace");
        trace.read(*input, *depth, *hiz);
        if (normal) {
          trace.read(*normal);
        }
        trace.write_color(ColorAttachment { raw, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
        RETURN_IF_ERROR(trace.attach_pipeline(
          this->config_.trace_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        trace.on_execute(
          [this, world_ptr, input, depth, hiz, normal](RenderContext& ctx) -> hierro::Status {
            const auto& camera = world_ptr->resource<FrameCamera>();
            const auto& settings = world_ptr->resource<SsrSettings>();
            auto& state = *this->state_;
            ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input));
            ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
            ASSIGN_OR_RETURN(auto hiz_image, ctx.sampled(*hiz));
            SampledImage normal_image {};
            if (normal) {
              ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
            }
            SsrTraceUbo ubo;
            ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
            ubo.view_proj = camera.proj * camera.view;
            ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
            ubo.params0 = glm::vec4(
              settings.max_distance,
              settings.thickness,
              settings.max_roughness,
              float(state.frame_index)
            );
            ubo.params1 = glm::vec4(
              normal ? 1.f : 0.f,
              float(std::clamp(settings.max_steps, 1u, 48u)),
              settings.enabled ? 1.f : 0.f,
              0.f
            );
            const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
            ubo.screen = glm::vec4(
              1.f / float(std::max(extent.width, 1u)),
              1.f / float(std::max(extent.height, 1u)),
              camera.near_plane,
              camera.far_plane
            );
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(
              SsrTracePush {
                color_image.image,
                color_image.sampler,
                depth_image.image,
                depth_image.sampler,
                hiz_image.image,
                hiz_image.sampler,
                normal_image.image,
                normal_image.sampler,
                ubo_address,
              }
            );
            ctx.draw(3);
            ++state.frame_index;
            return hierro::Ok();
          }
        );
        return hierro::Ok();
      }
    )
    .in_set<SsrTraceSet>();

  app
    .add_system(
      Stage::Startup,
      [this](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        auto& graph = render->graph();
        const auto input = graph.find_image(this->config_.input_color_name);
        const auto depth = graph.find_image(this->config_.depth_input_name);
        const auto hiz = graph.find_image(this->config_.hiz_input_name);
        const auto raw_found = graph.find_image("scene.ssr.raw");
        if (
          !input || !depth || !hiz || !raw_found || *input == SWAPCHAIN_ID
          || graph.find_image("scene.msaa_color").has_value()
        ) {
          return hierro::Ok();
        }
        const ImageId raw = *raw_found;
        const auto normal = graph.find_image(this->config_.normal_input_name);
        const auto albedo = graph.find_image(this->config_.albedo_input_name);
        auto* world_ptr = &world;
        const auto history = graph.add_color_target_scaled(this->config_.color_format, 2);
        const auto denoised = graph.add_color_target_scaled(this->config_.color_format, 2);
        graph.export_image(history);
        const auto output = graph.add_color_target(this->config_.color_format);
        graph.bind_image(this->config_.output_color_name, output);

        auto& denoise = graph.add_pass("ssr_denoise");
        denoise.read(raw, *hiz, history);
        if (normal) {
          denoise.read(*normal);
        }
        denoise.write_color(ColorAttachment { denoised, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
        RETURN_IF_ERROR(denoise.attach_pipeline(
          this->config_.denoise_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        denoise.on_execute(
          [this, world_ptr, raw, hiz, normal, history](RenderContext& ctx) -> hierro::Status {
            const auto& camera = world_ptr->resource<FrameCamera>();
            const auto& settings = world_ptr->resource<SsrSettings>();
            auto& state = *this->state_;
            const auto full_extent =
              world_ptr->resource<RenderDevice>().get_renderer().get_extent();
            const bool history_valid = state.active && state.extent == full_extent;
            const auto half_extent = ctx.extent();
            ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
            ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*hiz));
            ASSIGN_OR_RETURN(auto history_image, ctx.sampled(history));
            SampledImage normal_image {};
            if (normal) {
              ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
            }
            SsrDenoiseUbo ubo;
            ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
            ubo.prev_view_proj = state.prev_view_proj;
            ubo.params0 = glm::vec4(
              settings.temporal_blend,
              history_valid ? 1.f : 0.f,
              normal ? 1.f : 0.f,
              0.f
            );
            ubo.params1 = glm::vec4(
              1.f / float(std::max(full_extent.width, 1u)),
              1.f / float(std::max(full_extent.height, 1u)),
              1.f / float(std::max(half_extent.width, 1u)),
              1.f / float(std::max(half_extent.height, 1u))
            );
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(
              SsrDenoisePush {
                raw_image.image,
                raw_image.sampler,
                depth_image.image,
                depth_image.sampler,
                normal_image.image,
                normal_image.sampler,
                history_image.image,
                history_image.sampler,
                ubo_address,
              }
            );
            ctx.draw(3);
            state.extent = full_extent;
            state.prev_view_proj = camera.view_proj_unjittered;
            state.active = true;
            return hierro::Ok();
          }
        );

        auto& copy = graph.add_pass("ssr_copy_history");
        copy.read(denoised).write_color(
          ColorAttachment { history, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } }
        );
        RETURN_IF_ERROR(copy.attach_pipeline(
          this->config_.denoise_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        copy.on_execute([denoised](RenderContext& ctx) -> hierro::Status {
          ASSIGN_OR_RETURN(auto image, ctx.sampled(denoised));
          SsrDenoiseUbo ubo;
          ubo.params0 = glm::vec4(0.f, 0.f, 0.f, 1.f);
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(
            SsrDenoisePush {
              image.image,
              image.sampler,
              UINT32_MAX,
              UINT32_MAX,
              UINT32_MAX,
              UINT32_MAX,
              UINT32_MAX,
              UINT32_MAX,
              ubo_address,
            }
          );
          ctx.draw(3);
          return hierro::Ok();
        });

        auto& composite = graph.add_pass("ssr_composite");
        composite.read(*input, denoised, *depth);
        if (normal) {
          composite.read(*normal);
        }
        if (albedo) {
          composite.read(*albedo);
        }
        composite.write_color(ColorAttachment { output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
        RETURN_IF_ERROR(composite.attach_pipeline(
          this->config_.composite_shader_path,
          GraphicsPipelineState { .cull_mode = CullMode::eNone }
        ));
        composite.on_execute(
          [world_ptr, input, denoised, depth, albedo, normal](
            RenderContext& ctx
          ) -> hierro::Status {
            const auto& camera = world_ptr->resource<FrameCamera>();
            const auto& settings = world_ptr->resource<SsrSettings>();
            const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
            ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input));
            ASSIGN_OR_RETURN(auto reflection_image, ctx.sampled(denoised));
            ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
            SampledImage albedo_image {};
            SampledImage normal_image {};
            if (albedo) {
              ASSIGN_OR_RETURN(albedo_image, ctx.sampled(*albedo));
            }
            if (normal) {
              ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
            }
            SsrCompositeUbo ubo;
            ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
            ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
            ubo.params0 = glm::vec4(
              settings.intensity,
              settings.max_roughness,
              settings.debug_only ? 1.f : 0.f,
              0.f
            );
            ubo.params1 =
              glm::vec4(normal ? 1.f : 0.f, albedo ? 1.f : 0.f, settings.enabled ? 1.f : 0.f, 0.f);
            ubo.screen = glm::vec4(
              1.f / float(std::max(extent.width, 1u)),
              1.f / float(std::max(extent.height, 1u)),
              0.f,
              0.f
            );
            ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
            ctx.push_data(
              SsrCompositePush {
                color_image.image,
                color_image.sampler,
                reflection_image.image,
                reflection_image.sampler,
                depth_image.image,
                depth_image.sampler,
                albedo_image.image,
                albedo_image.sampler,
                normal_image.image,
                normal_image.sampler,
                ubo_address,
              }
            );
            ctx.draw(3);
            return hierro::Ok();
          }
        );
        return hierro::Ok();
      }
    )
    .in_set<SsrResolveSet>()
    .after<SsrTraceSet>()
    .after<SsrFallbackSet>();
  return hierro::Ok();
}

} // namespace hierro
