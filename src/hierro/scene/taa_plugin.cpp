#include "hierro/scene/taa_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) TaaUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 prev_view_proj { 1.f };
    glm::vec4 params0 { 0.f }; // x=jitter.x, y=jitter.y, z=blend, w=enabled
    glm::vec4 params1 { 0.f }; // x=history_valid, y=mode
  };

  static_assert(sizeof(TaaUbo) == 160);

  struct TaaPush {
    uint32_t current_tex = UINT32_MAX;
    uint32_t current_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t history_tex = UINT32_MAX;
    uint32_t history_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  struct TaaState {
    hierro::Extent2D extent {};
    bool valid = false;
  };
} // namespace

TaaPlugin::TaaPlugin(TaaConfig config) : config_(std::move(config)) {}

std::string_view TaaPlugin::name() const {
  return "taa";
}

std::optional<std::string_view> TaaPlugin::slot() const {
  return "anti_aliasing";
}

std::vector<PluginId> TaaPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> TaaPlugin::after_slots() const {
  return { "main_renderer", "skybox" };
}

hierro::Status TaaPlugin::build(App& app) {
  app.world().ensure_resource<TaaSettings>();
  app.world().ensure_resource<TaaState>();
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
    world.resource<FrameSceneData>().enable_jitter = true;
    auto* world_ptr = &world;
    const auto taa_output = graph.add_color_target(this->config_.color_format);
    const auto taa_history = graph.add_color_target(this->config_.color_format);
    graph.export_image(taa_history);
    graph.bind_image(this->config_.output_color_name, taa_output);

    auto& resolve = graph.add_pass("taa_resolve");
    resolve.read(*input_color, *depth, taa_history);
    resolve.write_color(ColorAttachment { taa_output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(resolve.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    resolve.on_execute(
      [world_ptr, input_color, depth, taa_history](RenderContext& ctx) -> hierro::Status {
        auto& state = world_ptr->resource<TaaState>();
        auto& frame = world_ptr->resource<FrameSceneData>();
        const auto& settings = world_ptr->resource<TaaSettings>();
        const auto extent = ctx.extent();
        const bool history_valid = state.valid && state.extent == extent && frame.history_valid;
        state.extent = extent;
        state.valid = true;
        ASSIGN_OR_RETURN(auto current, ctx.sampled(*input_color));
        ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
        ASSIGN_OR_RETURN(auto history, ctx.sampled(taa_history));
        TaaUbo ubo;
        ubo.inv_view_proj = glm::inverse(frame.proj_unjittered * frame.view);
        ubo.prev_view_proj = frame.prev_view_proj_unjittered;
        ubo.params0 = glm::vec4(
          frame.jitter_ndc.x,
          frame.jitter_ndc.y,
          settings.blend_factor,
          settings.enabled ? 1.f : 0.f
        );
        ubo.params1 = glm::vec4(
          history_valid ? 1.f : 0.f,
          0.f,
          1.f / float(std::max(1u, extent.width)),
          1.f / float(std::max(1u, extent.height))
        );
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(
          TaaPush {
            current.image,
            current.sampler,
            depth_image.image,
            depth_image.sampler,
            history.image,
            history.sampler,
            ubo_address,
          }
        );
        ctx.draw(3);
        frame.history_valid = true;
        return hierro::Ok();
      }
    );

    auto& copy = graph.add_pass("taa_copy_history");
    copy.read(taa_output)
      .write_color(ColorAttachment { taa_history, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
    RETURN_IF_ERROR(copy.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    copy.on_execute([taa_output](RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto current, ctx.sampled(taa_output));
      TaaUbo ubo;
      ubo.params1 = glm::vec4(1.f, 1.f, 0.f, 0.f);
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(
        TaaPush { current.image,
                  current.sampler,
                  UINT32_MAX,
                  UINT32_MAX,
                  UINT32_MAX,
                  UINT32_MAX,
                  ubo_address }
      );
      ctx.draw(3);
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
