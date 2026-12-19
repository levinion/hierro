#pragma once

#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_graph.hpp"
#include "hierro/render/render_device.hpp"
#include "hierro/render/render_targets.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/pbr/gbuffer_targets.hpp"
#include "hierro/scene/post/hiz_targets.hpp"
#include "hierro/scene/scene_targets.hpp"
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
  ImageId input_color = ImageId{};
  ImageId active_input = ImageId{};
  ImageId output_color = ImageId{};
  Extent2D extent {};
  glm::mat4 prev_view_proj { 1.f };
  uint64_t frame_index = 0;
  PassId trace_pass = PassId{};
  PassId denoise_pass = PassId{};
  PassId composite_pass = PassId{};
  PassId copy_history_pass = PassId{};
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
  bool ssgi = false;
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

  inline ImageId resolve_hiz(const HiZTargets& targets, bool ssgi) {
    if (targets.levels.empty()) {
      return ImageId{};
    }
    if (ssgi && targets.levels.size() > 1) {
      return targets.levels[1];
    }
    return targets.levels[0];
  }

  template <typename TargetsT>
  inline ImageId& raw_image(World& world) {
    return world.ensure_resource<TargetsT>().raw;
  }

  template <typename TargetsT>
  inline ImageId raw_image(const World& world) {
    const auto* targets = world.try_resource<TargetsT>();
    return targets ? targets->raw : ImageId{};
  }

  inline bool supported(
    const SceneTargets& targets,
    ImageId input,
    ImageId depth,
    ImageId hiz
  ) {
    return input != ImageId{} && depth != ImageId{}
      && hiz != ImageId{} && input != ImageId::swapchain()
      && targets.msaa_color == ImageId{};
  }

  inline std::string unsupported_reason(
    const ScreenSpaceEffectConfig& config,
    const SceneTargets& targets,
    ImageId input,
    ImageId depth,
    ImageId hiz
  ) {
    if (input == ImageId{}) {
      return config.pass_prefix + " skipped: missing scene color target";
    }
    if (depth == ImageId{}) {
      return config.pass_prefix + " skipped: missing scene depth target";
    }
    if (hiz == ImageId{}) {
      return config.pass_prefix + " skipped: missing scene Hi-Z target";
    }
    if (input == ImageId::swapchain()) {
      return config.pass_prefix + " skipped: color target is the swapchain";
    }
    if (targets.msaa_color != ImageId{}) {
      return config.pass_prefix + " skipped: MSAA is enabled";
    }
    return config.pass_prefix + " skipped";
  }
} // namespace detail

template <typename TargetsT>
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
  auto& targets = world.ensure_resource<SceneTargets>();
  state.active_input = targets.hdr_color;
  const auto set_enabled = [&](PassId id, bool value) {
    if (auto* pass = graph.pass(id); pass) {
      pass->set_enabled(value);
    }
  };
  if (auto* trace = graph.pass(state.trace_pass); trace) {
    trace->set_dynamic_read(state.active_input);
  }
  if (auto* composite = graph.pass(state.composite_pass); composite) {
    composite->set_dynamic_read(state.active_input);
  }
  set_enabled(state.trace_pass, enabled);
  set_enabled(state.denoise_pass, enabled);
  set_enabled(state.composite_pass, enabled);
  set_enabled(state.copy_history_pass, enabled);
  const PassId fallback_pass = world.ensure_resource<TargetsT>().rt_fallback_pass;
  set_enabled(fallback_pass, enabled);
  if (enabled) {
    targets.hdr_color = state.output_color;
  }
}

template <typename TargetsT>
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
      auto& targets = world.ensure_resource<SceneTargets>();
      auto& hiz_targets = world.ensure_resource<HiZTargets>();
      auto* gbuffer = world.try_resource<GbufferTargets>();
      const ImageId input = targets.hdr_color;
      const ImageId depth = targets.main_depth;
      const ImageId hiz = detail::resolve_hiz(hiz_targets, config.ssgi);
      if (!detail::supported(targets, input, depth, hiz)) {
        graph.add_diagnostic(detail::unsupported_reason(config, targets, input, depth, hiz));
        return hierro::Ok();
      }
      const ImageId normal = gbuffer ? gbuffer->normal : ImageId{};
      auto* world_ptr = &world;

      const auto raw = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      graph.set_debug_name(raw, config.ssgi ? "scene.ssgi.raw" : "scene.ssr.raw");
      detail::raw_image<TargetsT>(world) = raw;
      auto& trace = graph.add_pass(config.pass_prefix + "_trace");
      trace.set_phase(render_phases::kPostLighting);
      state_ptr->trace_pass = trace.id();
      trace.set_dynamic_read(input);
      trace.read(depth, hiz);
      if (normal != ImageId{}) {
        trace.read(normal);
      }
      trace.write_color(ColorAttachment { raw, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
      HIERRO_RETURN_IF_ERROR(trace.attach_pipeline(
        config.trace_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      trace.on_execute(
        [world_ptr, state_ptr, params, config, depth, hiz, normal](
          RenderContext& ctx
        ) -> hierro::Status {
          const auto& camera = world_ptr->resource<FrameCamera>();
          const ImageId source = state_ptr->active_input != ImageId{}
            ? state_ptr->active_input
            : state_ptr->input_color;
          HIERRO_ASSIGN_OR_RETURN(auto color_image, ctx.sampled(source));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
          HIERRO_ASSIGN_OR_RETURN(auto hiz_image, ctx.sampled(hiz));
          SampledImage normal_image {};
          if (normal != ImageId{}) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(normal));
          }
          const ScreenSpaceFrameInfo info {
            normal != ImageId{}, false, false, state_ptr->frame_index, {},
          };
          const auto params_ubo = params.trace(*world_ptr, info);
          detail::TraceUbo ubo;
          ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
          ubo.view_proj = camera.proj * camera.view;
          ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
          ubo.params0 = params_ubo.params0;
          ubo.params1 = params_ubo.params1;
          const auto extent = world_ptr->resource<RenderDevice>().graph().render_extent();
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

template <typename TargetsT>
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
      auto& targets = world.ensure_resource<SceneTargets>();
      auto& hiz_targets = world.ensure_resource<HiZTargets>();
      auto* gbuffer = world.try_resource<GbufferTargets>();
      const ImageId input = targets.hdr_color;
      const ImageId depth = targets.main_depth;
      const ImageId hiz = detail::resolve_hiz(hiz_targets, config.ssgi);
      const ImageId raw_found = detail::raw_image<TargetsT>(world);
      if (!detail::supported(targets, input, depth, hiz)) {
        graph.add_diagnostic(detail::unsupported_reason(config, targets, input, depth, hiz));
        return hierro::Ok();
      }
      if (raw_found == ImageId{}) {
        graph.add_diagnostic(config.pass_prefix + " skipped: missing raw trace target");
        return hierro::Ok();
      }
      const ImageId normal = gbuffer ? gbuffer->normal : ImageId{};
      const ImageId albedo = gbuffer ? gbuffer->albedo : ImageId{};
      auto* world_ptr = &world;
      const ImageId raw = raw_found;
      const ImageId hiz_input = hiz;

      const auto history = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      const auto denoised = graph.add_color_target_scaled(config.color_format, config.raw_divisor);
      graph.export_image(history);
      const auto output = graph.add_color_target(config.color_format);
      targets.hdr_color = output;
      state_ptr->input_color = input;
      state_ptr->active_input = input;
      state_ptr->output_color = output;
      state_ptr->registered = true;

      auto& denoise = graph.add_pass(config.pass_prefix + "_denoise");
      denoise.set_phase(render_phases::kPostLighting);
      state_ptr->denoise_pass = denoise.id();
      denoise.read(raw, hiz_input, history);
      if (normal != ImageId{}) {
        denoise.read(normal);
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
          const auto full_extent = world_ptr->resource<RenderDevice>().graph().render_extent();
          const bool history_valid = state_ptr->active && state_ptr->extent == full_extent;
          const auto half_extent = ctx.extent();
          HIERRO_ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(hiz_input));
          HIERRO_ASSIGN_OR_RETURN(auto history_image, ctx.sampled(history));
          SampledImage normal_image {};
          if (normal != ImageId{}) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(normal));
          }
          const ScreenSpaceFrameInfo info {
            normal != ImageId{}, false, history_valid, state_ptr->frame_index, half_extent,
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
      state_ptr->copy_history_pass = copy_history.id();

      auto& composite = graph.add_pass(config.pass_prefix + "_composite");
      composite.set_phase(render_phases::kPostLighting);
      state_ptr->composite_pass = composite.id();
      composite.set_dynamic_read(input);
      composite.read(denoised, depth);
      if (normal != ImageId{}) {
        composite.read(normal);
      }
      if (albedo != ImageId{}) {
        composite.read(albedo);
      }
      composite.write_color(ColorAttachment { output, LoadOp::eClear, { 0.f, 0.f, 0.f, 1.f } });
      HIERRO_RETURN_IF_ERROR(composite.attach_pipeline(
        config.composite_shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      ));
      composite.on_execute(
        [world_ptr, state_ptr, params, denoised, depth, albedo, normal](
          RenderContext& ctx
        ) -> hierro::Status {
          const auto& camera = world_ptr->resource<FrameCamera>();
          const auto extent = world_ptr->resource<RenderDevice>().graph().render_extent();
          const ImageId source = state_ptr->active_input != ImageId{}
            ? state_ptr->active_input
            : state_ptr->input_color;
          HIERRO_ASSIGN_OR_RETURN(auto color_image, ctx.sampled(source));
          HIERRO_ASSIGN_OR_RETURN(auto effect_image, ctx.sampled(denoised));
          HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(depth));
          SampledImage albedo_image {};
          SampledImage normal_image {};
          if (albedo != ImageId{}) {
            HIERRO_ASSIGN_OR_RETURN(albedo_image, ctx.sampled(albedo));
          }
          if (normal != ImageId{}) {
            HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(normal));
          }
          const ScreenSpaceFrameInfo info {
            normal != ImageId{}, albedo != ImageId{}, false, 0, {},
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
