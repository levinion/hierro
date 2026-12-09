#pragma once

#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_graph.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <utility>

namespace hierro::scene_internal {

inline entt::entity find_primary_camera_entity(World& world) {
  entt::entity primary = entt::null;
  int32_t primary_order = 0;
  for (const auto entity : world.registry().view<const Camera>()) {
    const auto& camera = world.registry().get<Camera>(entity);
    if (!camera.active || camera.target.kind != CameraTargetKind::PrimaryWindow) {
      continue;
    }
    if (primary == entt::null || camera.order < primary_order) {
      primary = entity;
      primary_order = camera.order;
    }
  }
  return primary;
}

struct ScreenSpaceEffectState {
  bool active = false;
  bool registered = false;
  ImageId input_color = INVALID_IMAGE_ID;
  ImageId output_color = INVALID_IMAGE_ID;
  Extent2D extent {};
  glm::mat4 prev_view_proj { 1.f };
  uint64_t frame_index = 0;
};

struct ScreenSpaceUboPair {
  glm::vec4 params0 { 0.f };
  glm::vec4 params1 { 0.f };
};

struct ScreenSpaceFrameInfo {
  bool has_normal = false;
  bool has_albedo = false;
  bool history_valid = false;
  uint64_t frame_index = 0;
  Extent2D pass_extent {};
};

using ScreenSpaceParamsFn = std::function<ScreenSpaceUboPair(World&, const ScreenSpaceFrameInfo&)>;

struct ScreenSpaceParams {
  ScreenSpaceParamsFn trace;
  ScreenSpaceParamsFn denoise;
  ScreenSpaceParamsFn composite;
};

struct ScreenSpaceEffectConfig {
  std::string pass_prefix;
  std::string raw_image_name;
  std::string input_color_name;
  std::string depth_input_name;
  std::string normal_input_name;
  std::string albedo_input_name;
  std::string hiz_input_name;
  std::string hiz_fallback_name;
  std::string output_color_name;
  Format color_format = Format::eR16G16B16A16F;
  uint32_t raw_divisor = 2;
  std::filesystem::path trace_shader_path;
  std::filesystem::path denoise_shader_path;
  std::filesystem::path composite_shader_path;
};

namespace detail {
  struct alignas(16) TraceUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 0.f };
    glm::vec4 params1 { 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  };

  static_assert(sizeof(TraceUbo) == 192);

  struct TracePush {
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

  static_assert(sizeof(TracePush) == 40);

  struct alignas(16) DenoiseUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 prev_view_proj { 1.f };
    glm::vec4 params0 { 0.f };
    glm::vec4 params1 { 0.f };
  };

  static_assert(sizeof(DenoiseUbo) == 160);

  struct DenoisePush {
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

  static_assert(sizeof(DenoisePush) == 40);

  struct alignas(16) CompositeUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 params0 { 0.f };
    glm::vec4 params1 { 0.f };
    glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.f, 0.f };
  };

  static_assert(sizeof(CompositeUbo) == 128);

  struct CompositePush {
    uint32_t color_tex = UINT32_MAX;
    uint32_t color_samp = UINT32_MAX;
    uint32_t effect_tex = UINT32_MAX;
    uint32_t effect_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  static_assert(sizeof(CompositePush) == 48);

  inline std::optional<ImageId>
  resolve_hiz(RenderGraph& graph, const ScreenSpaceEffectConfig& config) {
    if (const auto hiz = graph.find_image(config.hiz_input_name); hiz) {
      return hiz;
    }
    if (!config.hiz_fallback_name.empty()) {
      return graph.find_image(config.hiz_fallback_name);
    }
    return std::nullopt;
  }

  inline bool blocked_by_msaa(const RenderGraph& graph) {
    return graph.find_image(std::string(graph_slots::kMsaaColor)).has_value();
  }

  inline bool supported(
    const RenderGraph& graph,
    std::optional<ImageId> input,
    std::optional<ImageId> depth,
    std::optional<ImageId> hiz,
    bool require_hiz = true
  ) {
    return input && depth && (!require_hiz || hiz) && *input != SWAPCHAIN_ID
      && !blocked_by_msaa(graph);
  }

  inline std::string unsupported_reason(
    const ScreenSpaceEffectConfig& config,
    std::optional<ImageId> input,
    std::optional<ImageId> depth,
    std::optional<ImageId> hiz
  ) {
    if (!input) {
      return config.pass_prefix + " skipped: missing " + config.input_color_name;
    }
    if (!depth) {
      return config.pass_prefix + " skipped: missing " + config.depth_input_name;
    }
    if (!hiz) {
      return config.pass_prefix + " skipped: missing " + config.hiz_input_name;
    }
    if (*input == SWAPCHAIN_ID) {
      return config.pass_prefix + " skipped: color target is the swapchain";
    }
    return config.pass_prefix + " skipped: MSAA is enabled";
  }
} // namespace detail

inline void set_screen_space_active(
  World& world,
  const ScreenSpaceEffectConfig& config,
  ScreenSpaceEffectState& state,
  bool enabled
) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render || !state.registered) {
    return;
  }
  auto& graph = render->graph();
  if (enabled && state.output_color != INVALID_IMAGE_ID) {
    graph.bind_image(config.output_color_name, state.output_color);
  } else if (!enabled && state.input_color != INVALID_IMAGE_ID) {
    graph.bind_image(config.output_color_name, state.input_color);
  }
  for (const auto& name : { config.pass_prefix + "_trace",
                            config.pass_prefix + "_denoise",
                            config.pass_prefix + "_composite",
                            config.pass_prefix + "_copy_history",
                            config.pass_prefix + "_rt_fallback" }) {
    if (auto* pass = graph.find_pass(name); pass) {
      pass->set_enabled(enabled);
    }
  }
}

inline SystemBuilder build_screen_space_trace(
  App& app,
  ScreenSpaceEffectConfig config,
  ScreenSpaceEffectState& state,
  ScreenSpaceParams params
) {
  auto* state_ptr = &state;
  return app.add_system(
    Stage::Startup,
    [config = std::move(config),
     state_ptr,
     params = std::move(params)](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return hierro::Ok();
      }
      auto& graph = render->graph();
      const auto input = graph.find_image(config.input_color_name);
      const auto depth = graph.find_image(config.depth_input_name);
      const auto hiz = detail::resolve_hiz(graph, config);
      if (!detail::supported(graph, input, depth, hiz)) {
        graph.add_diagnostic(detail::unsupported_reason(config, input, depth, hiz));
        return hierro::Ok();
      }
      const auto normal = graph.find_image(config.normal_input_name);
      auto* world_ptr = &world;

      const auto raw = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      graph.bind_image(config.raw_image_name, raw);
      auto& trace = graph.add_pass(config.pass_prefix + "_trace");
      trace.set_phase(render_phases::kPostLighting);
      trace.read(*input, *depth, *hiz);
      if (normal) {
        trace.read(*normal);
      }
      trace.write_color(ColorAttachment { raw, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
      HIERRO_RETURN_IF_ERROR(trace.attach_pipeline(
        config.trace_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      trace.on_execute(
        [world_ptr, state_ptr, params, config, input, depth, hiz, normal](
          RenderContext& ctx
        ) -> hierro::Status {
          const auto& camera = world_ptr->resource<FrameCamera>();
          HIERRO_ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
          HIERRO_ASSIGN_OR_RETURN(auto hiz_image, ctx.sampled(*hiz));
          SampledImage normal_image {};
          if (normal) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
          }
          const ScreenSpaceFrameInfo info {
            normal.has_value(), false, false, state_ptr->frame_index, {},
          };
          const auto params_ubo = params.trace(*world_ptr, info);
          detail::TraceUbo ubo;
          ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
          ubo.view_proj = camera.proj * camera.view;
          ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
          ubo.params0 = params_ubo.params0;
          ubo.params1 = params_ubo.params1;
          const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
          ubo.screen = glm::vec4(
            1.f / float(std::max(extent.width, 1u)),
            1.f / float(std::max(extent.height, 1u)),
            camera.near_plane,
            camera.far_plane
          );
          HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(
            detail::TracePush {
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
          ++state_ptr->frame_index;
          return hierro::Ok();
        }
      );
      return hierro::Ok();
    }
  );
}

inline SystemBuilder build_screen_space_resolve(
  App& app,
  ScreenSpaceEffectConfig config,
  ScreenSpaceEffectState& state,
  ScreenSpaceParams params
) {
  auto* state_ptr = &state;
  return app.add_system(
    Stage::Startup,
    [config = std::move(config),
     state_ptr,
     params = std::move(params)](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return hierro::Ok();
      }
      auto& graph = render->graph();
      const auto input = graph.find_image(config.input_color_name);
      const auto depth = graph.find_image(config.depth_input_name);
      const auto hiz = detail::resolve_hiz(graph, config);
      const auto raw_found = graph.find_image(config.raw_image_name);
      if (!detail::supported(graph, input, depth, hiz)) {
        graph.add_diagnostic(detail::unsupported_reason(config, input, depth, hiz));
        return hierro::Ok();
      }
      if (!raw_found) {
        graph.add_diagnostic(config.pass_prefix + " skipped: missing " + config.raw_image_name);
        return hierro::Ok();
      }
      const auto normal = graph.find_image(config.normal_input_name);
      const auto albedo = graph.find_image(config.albedo_input_name);
      auto* world_ptr = &world;
      const ImageId raw = *raw_found;
      const ImageId hiz_input = *hiz;

      const auto history = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      const auto denoised = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      graph.export_image(history);
      const auto output = graph.add_color_target(config.color_format);
      graph.bind_image(config.output_color_name, output);
      state_ptr->input_color = *input;
      state_ptr->output_color = output;
      state_ptr->registered = true;

      auto& denoise = graph.add_pass(config.pass_prefix + "_denoise");
      denoise.set_phase(render_phases::kPostLighting);
      denoise.read(raw, hiz_input, history);
      if (normal) {
        denoise.read(*normal);
      }
      denoise.write_color(ColorAttachment { denoised, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
      HIERRO_RETURN_IF_ERROR(denoise.attach_pipeline(
        config.denoise_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      denoise.on_execute(
        [world_ptr, state_ptr, params, raw, hiz_input, normal, history](
          RenderContext& ctx
        ) -> hierro::Status {
          const auto& camera = world_ptr->resource<FrameCamera>();
          const auto full_extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
          const bool history_valid = state_ptr->active && state_ptr->extent == full_extent;
          const auto half_extent = ctx.extent();
          HIERRO_ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(hiz_input));
          HIERRO_ASSIGN_OR_RETURN(auto history_image, ctx.sampled(history));
          SampledImage normal_image {};
          if (normal) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
          }
          const ScreenSpaceFrameInfo info {
            normal.has_value(), false, history_valid, state_ptr->frame_index, half_extent,
          };
          const auto params_ubo = params.denoise(*world_ptr, info);
          detail::DenoiseUbo ubo;
          ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
          ubo.prev_view_proj = state_ptr->prev_view_proj;
          ubo.params0 = params_ubo.params0;
          ubo.params1 = params_ubo.params1;
          HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(
            detail::DenoisePush {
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
          state_ptr->extent = full_extent;
          state_ptr->prev_view_proj = camera.view_proj_unjittered;
          state_ptr->active = true;
          return hierro::Ok();
        }
      );

      auto& copy_history =
        graph.add_copy_pass(config.pass_prefix + "_copy_history", denoised, history);
      copy_history.set_phase(render_phases::kPostLighting);

      auto& composite = graph.add_pass(config.pass_prefix + "_composite");
      composite.set_phase(render_phases::kPostLighting);
      composite.read(*input, denoised, *depth);
      if (normal) {
        composite.read(*normal);
      }
      if (albedo) {
        composite.read(*albedo);
      }
      composite.write_color(ColorAttachment { output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
      HIERRO_RETURN_IF_ERROR(composite.attach_pipeline(
        config.composite_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      composite.on_execute(
        [world_ptr, params, input, denoised, depth, albedo, normal](
          RenderContext& ctx
        ) -> hierro::Status {
          const auto& camera = world_ptr->resource<FrameCamera>();
          const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
          HIERRO_ASSIGN_OR_RETURN(auto color_image, ctx.sampled(*input));
          HIERRO_ASSIGN_OR_RETURN(auto effect_image, ctx.sampled(denoised));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(*depth));
          SampledImage albedo_image {};
          SampledImage normal_image {};
          if (albedo) {
            HIERRO_ASSIGN_OR_RETURN(albedo_image, ctx.sampled(*albedo));
          }
          if (normal) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
          }
          const ScreenSpaceFrameInfo info {
            normal.has_value(), albedo.has_value(), false, 0, {},
          };
          const auto params_ubo = params.composite(*world_ptr, info);
          detail::CompositeUbo ubo;
          ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
          ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
          ubo.params0 = params_ubo.params0;
          ubo.params1 = params_ubo.params1;
          ubo.screen = glm::vec4(
            1.f / float(std::max(extent.width, 1u)),
            1.f / float(std::max(extent.height, 1u)),
            0.f,
            0.f
          );
          HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(
            detail::CompositePush {
              color_image.image,
              color_image.sampler,
              effect_image.image,
              effect_image.sampler,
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
  );
}

} // namespace hierro::scene_internal
