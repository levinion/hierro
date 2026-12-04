#include "hierro/scene/ssrt_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct HizPush {
    uint32_t src_tex = UINT32_MAX;
    uint32_t src_samp = UINT32_MAX;
    int32_t src_width = 1;
    int32_t src_height = 1;
  };

  static_assert(sizeof(HizPush) == 16);

  struct alignas(16) TraceUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 25.f, 0.35f, 0.65f, 0.f };
    glm::vec4 params1 { 0.f, 1.f, 1.f, 28.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(TraceUbo) == 192);

  struct TracePush {
    uint32_t color_tex = UINT32_MAX;
    uint32_t color_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t hiz0_tex = UINT32_MAX;
    uint32_t hiz0_samp = UINT32_MAX;
    uint32_t hiz1_tex = UINT32_MAX;
    uint32_t hiz1_samp = UINT32_MAX;
    uint32_t hiz2_tex = UINT32_MAX;
    uint32_t hiz2_samp = UINT32_MAX;
    uint32_t hiz3_tex = UINT32_MAX;
    uint32_t hiz3_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(TracePush) == 64);

  struct alignas(16) DenoiseUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 prev_view_proj { 1.f };
    glm::vec4 params0 { 0.12f, 0.f, 0.f, 0.f };
    glm::vec4 params1 { 1.f / 800.f, 1.f / 600.f, 1.f / 400.f, 1.f / 300.f };
  };

  static_assert(sizeof(DenoiseUbo) == 160);

  struct DenoisePush {
    uint32_t raw_ssr_tex = UINT32_MAX;
    uint32_t raw_ssr_samp = UINT32_MAX;
    uint32_t raw_ssgi_tex = UINT32_MAX;
    uint32_t raw_ssgi_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t history_ssr_tex = UINT32_MAX;
    uint32_t history_ssr_samp = UINT32_MAX;
    uint32_t history_ssgi_tex = UINT32_MAX;
    uint32_t history_ssgi_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(DenoisePush) == 56);

  struct alignas(16) CompositeUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 1.f, 0.65f, 1.2f, 0.f };
    glm::vec4 params1 { 0.f, 0.f, 0.f, 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.f, 0.f };
  };

  static_assert(sizeof(CompositeUbo) == 128);

  struct CompositePush {
    uint32_t color_tex = UINT32_MAX;
    uint32_t color_samp = UINT32_MAX;
    uint32_t ssr_tex = UINT32_MAX;
    uint32_t ssr_samp = UINT32_MAX;
    uint32_t ssgi_tex = UINT32_MAX;
    uint32_t ssgi_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(CompositePush) == 56);

} // namespace

struct SsrtPlugin::State {
  bool active = false;
  Extent2D extent {};
  glm::mat4 prev_view_proj { 1.f };
  uint64_t frame_index = 0;
};

SsrtPlugin::SsrtPlugin(SsrtConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {}

SsrtPlugin::~SsrtPlugin() = default;

std::string_view SsrtPlugin::name() const {
  return "ssrt";
}

std::optional<std::string_view> SsrtPlugin::slot() const {
  return "ssrt";
}

std::vector<PluginId> SsrtPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> SsrtPlugin::after_slots() const {
  return { "main_renderer", "skybox" };
}

hierro::Status SsrtPlugin::build(App& app) {
  app.world().ensure_resource<SsrtSettings>();
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const auto input_color = graph.find_image(this->config_.input_color_name);
    const auto depth = graph.find_image(this->config_.depth_input_name);
    if (
      !input_color || !depth || *input_color == SWAPCHAIN_ID
      || graph.find_image("scene.msaa_color").has_value()
    ) {
      return hierro::Ok();
    }
    const auto normal = graph.find_image(this->config_.normal_input_name);
    const auto albedo = graph.find_image(this->config_.albedo_input_name);
    auto* world_ptr = &world;
    std::array<ImageId, 4> hiz {};
    const std::array<uint32_t, 4> hiz_divisors { 2, 4, 8, 16 };
    for (uint32_t i = 0; i < hiz.size(); ++i) {
      hiz[i] = graph.add_color_target_scaled(Format::eR32Sfloat, hiz_divisors[i]);
    }
    graph.bind_image("scene.hiz_0", hiz[0]);

    const auto raw_ssr = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto raw_ssgi = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto ssr_history = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto ssgi_history = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto denoised_ssr = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    const auto denoised_ssgi = graph.add_color_target_scaled(Format::eR16G16B16A16F, 2);
    graph.export_image(ssr_history);
    graph.export_image(ssgi_history);
    const auto ssrt_output = graph.add_color_target(this->config_.color_format);
    graph.bind_image(this->config_.output_color_name, ssrt_output);

    const auto add_hiz_pass =
      [&](std::string name, ImageId source, ImageId destination, uint32_t source_divisor)
      -> hierro::Status {
      auto& pass = graph.add_pass(std::move(name));
      pass.read(source);
      pass.write_color(ColorAttachment { destination, LoadOp::eClear, { 1.f, 0.f, 0.f, 1.f } });
      RETURN_IF_ERROR(pass.attach_pipeline(
        this->config_.hiz_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      pass.on_execute([world_ptr, source, source_divisor](RenderContext& ctx) -> hierro::Status {
        ASSIGN_OR_RETURN(auto sampled_source, ctx.sampled(source));
        const auto full_extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
        const uint32_t source_width = std::max(1u, full_extent.width / source_divisor);
        const uint32_t source_height = std::max(1u, full_extent.height / source_divisor);
        ctx.push_data(
          HizPush {
            sampled_source.image,
            sampled_source.sampler,
            static_cast<int32_t>(source_width),
            static_cast<int32_t>(source_height),
          }
        );
        ctx.draw(3);
        return hierro::Ok();
      });
      return hierro::Ok();
    };

    RETURN_IF_ERROR(add_hiz_pass("ssrt_hiz_0", *depth, hiz[0], 1));
    RETURN_IF_ERROR(add_hiz_pass("ssrt_hiz_1", hiz[0], hiz[1], 2));
    RETURN_IF_ERROR(add_hiz_pass("ssrt_hiz_2", hiz[1], hiz[2], 4));
    RETURN_IF_ERROR(add_hiz_pass("ssrt_hiz_3", hiz[2], hiz[3], 8));

    auto& trace = graph.add_pass("ssrt_trace");
    trace.read(*input_color, *depth, hiz[0], hiz[1], hiz[2], hiz[3]);
    if (normal) {
      trace.read(*normal);
    }
    trace.write_color(ColorAttachment { raw_ssr, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .write_color(ColorAttachment { raw_ssgi, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(trace.attach_pipeline(
      this->config_.trace_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    trace.on_execute(
      [this, world_ptr, input_color, depth, hiz, normal](RenderContext& ctx) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& settings = world_ptr->resource<SsrtSettings>();
        auto& state = *this->state_;
        ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input_color));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
        ASSIGN_OR_RETURN(auto hiz0_image, ctx.sampled(hiz[0]));
        ASSIGN_OR_RETURN(auto hiz1_image, ctx.sampled(hiz[1]));
        ASSIGN_OR_RETURN(auto hiz2_image, ctx.sampled(hiz[2]));
        ASSIGN_OR_RETURN(auto hiz3_image, ctx.sampled(hiz[3]));
        SampledImage normal_image {};
        if (normal) {
          ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
        }
        TraceUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
        ubo.view_proj = camera.proj * camera.view;
        ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        ubo.params0 = glm::vec4(
          settings.max_distance,
          settings.thickness,
          settings.ssr_max_roughness,
          static_cast<float>(state.frame_index)
        );
        ubo.params1 = glm::vec4(
          normal.has_value() ? 1.f : 0.f,
          settings.enable_ssr ? 1.f : 0.f,
          settings.enable_ssgi ? 1.f : 0.f,
          float(std::clamp(settings.max_steps, 1u, 48u))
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
          TracePush {
            color_image.image,
            color_image.sampler,
            depth_image.image,
            depth_image.sampler,
            hiz0_image.image,
            hiz0_image.sampler,
            hiz1_image.image,
            hiz1_image.sampler,
            hiz2_image.image,
            hiz2_image.sampler,
            hiz3_image.image,
            hiz3_image.sampler,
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

    auto& denoise = graph.add_pass("ssrt_denoise");
    const auto denoise_depth = hiz[0];
    denoise.read(raw_ssr, raw_ssgi, denoise_depth, ssr_history, ssgi_history);
    if (normal) {
      denoise.read(*normal);
    }
    denoise.write_color(ColorAttachment { denoised_ssr, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .write_color(ColorAttachment { denoised_ssgi, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(denoise.attach_pipeline(
      this->config_.denoise_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    denoise.on_execute(
      [this, world_ptr, raw_ssr, raw_ssgi, denoise_depth, normal, ssr_history, ssgi_history](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& settings = world_ptr->resource<SsrtSettings>();
        auto& state = *this->state_;
        const auto full_extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
        const bool history_valid = state.active && state.extent == full_extent;
        const auto raw_extent = ctx.extent();
        ASSIGN_OR_RETURN(auto raw_ssr_image, ctx.sampled(raw_ssr));
        ASSIGN_OR_RETURN(auto raw_ssgi_image, ctx.sampled(raw_ssgi));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(denoise_depth));
        ASSIGN_OR_RETURN(auto history_ssr_image, ctx.sampled(ssr_history));
        ASSIGN_OR_RETURN(auto history_ssgi_image, ctx.sampled(ssgi_history));
        SampledImage normal_image {};
        if (normal) {
          ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
        }
        DenoiseUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
        ubo.prev_view_proj = state.prev_view_proj;
        ubo.params0 = glm::vec4(
          settings.temporal_blend,
          history_valid ? 1.f : 0.f,
          normal.has_value() ? 1.f : 0.f,
          0.f
        );
        ubo.params1 = glm::vec4(
          1.f / float(std::max(full_extent.width, 1u)),
          1.f / float(std::max(full_extent.height, 1u)),
          1.f / float(std::max(raw_extent.width, 1u)),
          1.f / float(std::max(raw_extent.height, 1u))
        );
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          DenoisePush {
            raw_ssr_image.image,
            raw_ssr_image.sampler,
            raw_ssgi_image.image,
            raw_ssgi_image.sampler,
            depth_image.image,
            depth_image.sampler,
            normal_image.image,
            normal_image.sampler,
            history_ssr_image.image,
            history_ssr_image.sampler,
            history_ssgi_image.image,
            history_ssgi_image.sampler,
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

    auto& copy = graph.add_pass("ssrt_copy_history");
    copy.read(denoised_ssr, denoised_ssgi)
      .write_color(ColorAttachment { ssr_history, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } })
      .write_color(ColorAttachment { ssgi_history, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(copy.attach_pipeline(
      this->config_.denoise_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    copy.on_execute([denoised_ssr, denoised_ssgi](RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto ssr_image, ctx.sampled(denoised_ssr));
      ASSIGN_OR_RETURN(auto ssgi_image, ctx.sampled(denoised_ssgi));
      DenoiseUbo ubo;
      ubo.params0 = glm::vec4(0.f, 0.f, 0.f, 1.f);
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(
        DenoisePush {
          ssr_image.image,
          ssr_image.sampler,
          ssgi_image.image,
          ssgi_image.sampler,
          UINT32_MAX,
          UINT32_MAX,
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

    auto& composite = graph.add_pass("ssrt_composite");
    composite.read(*input_color, denoised_ssr, denoised_ssgi, *depth);
    if (albedo) {
      composite.read(*albedo);
    }
    if (normal) {
      composite.read(*normal);
    }
    composite.write_color(ColorAttachment { ssrt_output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(composite.attach_pipeline(
      this->config_.composite_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    composite.on_execute(
      [world_ptr, input_color, denoised_ssr, denoised_ssgi, depth, albedo, normal](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& settings = world_ptr->resource<SsrtSettings>();
        const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
        ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input_color));
        ASSIGN_OR_RETURN(auto ssr_image, ctx.sampled(denoised_ssr));
        ASSIGN_OR_RETURN(auto ssgi_image, ctx.sampled(denoised_ssgi));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
        SampledImage albedo_image {};
        SampledImage normal_image {};
        if (albedo) {
          ASSIGN_OR_RETURN(albedo_image, ctx.sampled(*albedo));
        }
        if (normal) {
          ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
        }
        CompositeUbo ubo;
        ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
        ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        ubo.params0 = glm::vec4(
          settings.ssr_intensity,
          settings.ssr_max_roughness,
          settings.ssgi_intensity,
          static_cast<float>(settings.debug_view)
        );
        ubo.params1 = glm::vec4(normal ? 1.f : 0.f, albedo ? 1.f : 0.f, 0.f, 0.f);
        ubo.screen = glm::vec4(
          1.f / float(std::max(extent.width, 1u)),
          1.f / float(std::max(extent.height, 1u)),
          0.f,
          0.f
        );
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          CompositePush {
            color_image.image,
            color_image.sampler,
            ssr_image.image,
            ssr_image.sampler,
            ssgi_image.image,
            ssgi_image.sampler,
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
    this->state_->active = true;
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
