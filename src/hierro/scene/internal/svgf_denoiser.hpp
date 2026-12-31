#pragma once

#include "hierro/core/status.hpp"
#include "hierro/core/types.hpp"
#include "hierro/core/world.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_device.hpp"
#include "hierro/render/render_graph.hpp"
#include "hierro/render/render_targets.hpp"
#include "hierro/scene/extract.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hierro::scene_internal {

struct SvgfConfig {
  std::string pass_prefix;
  Format color_format = Format::eR16G16B16A16F;
  uint32_t divisor = 2;
  uint32_t atrous_iterations = 3;
  bool roughness_weight_mode = false;
  std::filesystem::path temporal_shader_path = "shaders/hierro_scene_svgf_temporal.spv";
  std::filesystem::path atrous_shader_path = "shaders/hierro_scene_svgf_atrous.spv";
};

struct SvgfFrameParams {
  float min_alpha = 0.12f;
  float max_history = 32.f;
  float sigma_depth = 0.1f;
  float sigma_normal = 64.f;
  float sigma_luma = 4.f;
};

struct SvgfState {
  bool active = false;
  Extent2D extent {};
  glm::mat4 prev_view_proj { 1.f };
};

struct SvgfInputs {
  ImageId raw {};
  ImageId depth {};
  ImageId normal {};
  int32_t phase = render_phases::kPostLighting;
};

struct SvgfOutputs {
  ImageId denoised_color {};
  std::vector<PassId> passes;
};

struct alignas(16) SvgfTemporalUbo {
  glm::mat4 inv_view_proj { 1.f };
  glm::mat4 prev_view_proj { 1.f };
  glm::vec4 camera_pos { 0.f };
  glm::vec4 params0 { 0.f }; // near_plane, far_plane, history_valid, max_history
  glm::vec4 params1 { 0.f }; // min_alpha, sigma_depth, sigma_normal, sigma_luma
  glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.f, 0.f };
};

static_assert(sizeof(SvgfTemporalUbo) == 192);

struct SvgfTemporalPush {
  uint32_t raw_tex = UINT32_MAX;
  uint32_t raw_samp = UINT32_MAX;
  uint32_t depth_tex = UINT32_MAX;
  uint32_t depth_samp = UINT32_MAX;
  uint32_t normal_tex = UINT32_MAX;
  uint32_t normal_samp = UINT32_MAX;
  uint32_t history_color_tex = UINT32_MAX;
  uint32_t history_color_samp = UINT32_MAX;
  uint32_t history_moments_tex = UINT32_MAX;
  uint32_t history_moments_samp = UINT32_MAX;
  uint32_t history_geo_tex = UINT32_MAX;
  uint32_t history_geo_samp = UINT32_MAX;
  GpuAddress ubo = 0;
};

static_assert(sizeof(SvgfTemporalPush) == 56);

struct alignas(16) SvgfAtrousUbo {
  glm::mat4 inv_view_proj { 1.f };
  glm::vec4 camera_pos { 0.f };
  glm::vec4 params0 { 0.f }; // near_plane, far_plane, step_size, roughness_scale_enabled
  glm::vec4 params1 { 0.f }; // sigma_depth, sigma_normal, sigma_luma, 0
  glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.f, 0.f };
};

static_assert(sizeof(SvgfAtrousUbo) == 128);

struct SvgfAtrousPush {
  uint32_t color_tex = UINT32_MAX;
  uint32_t color_samp = UINT32_MAX;
  uint32_t moments_tex = UINT32_MAX;
  uint32_t moments_samp = UINT32_MAX;
  uint32_t depth_tex = UINT32_MAX;
  uint32_t depth_samp = UINT32_MAX;
  uint32_t normal_tex = UINT32_MAX;
  uint32_t normal_samp = UINT32_MAX;
  GpuAddress ubo = 0;
};

static_assert(sizeof(SvgfAtrousPush) == 40);

namespace svgf_detail {
  struct TemporalImages {
    ImageId raw {};
    ImageId depth {};
    ImageId normal {};
    ImageId history_color {};
    ImageId history_moments {};
    ImageId history_geo {};
  };

  struct AtrousImages {
    ImageId color {};
    ImageId moments {};
    ImageId depth {};
    ImageId normal {};
  };

  inline hierro::Status execute_temporal(
    World& world,
    RenderContext& ctx,
    SvgfState& state,
    const TemporalImages& images,
    const SvgfFrameParams& params
  ) {
    const auto& camera = world.resource<FrameCamera>();
    const auto full_extent = world.resource<RenderDevice>().graph().render_extent();
    const bool history_valid = state.active && state.extent == full_extent;
    const auto pass_extent = ctx.extent();
    HIERRO_ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(images.raw));
    HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(images.depth));
    SampledImage normal_image {};
    if (images.normal != ImageId{}) {
      HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(images.normal));
    }
    HIERRO_ASSIGN_OR_RETURN(auto history_color, ctx.sampled(images.history_color));
    HIERRO_ASSIGN_OR_RETURN(auto history_moments, ctx.sampled(images.history_moments));
    HIERRO_ASSIGN_OR_RETURN(auto history_geo, ctx.sampled(images.history_geo));

    SvgfTemporalUbo ubo;
    ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
    ubo.prev_view_proj = state.prev_view_proj;
    ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
    ubo.params0 = glm::vec4(
      camera.near_plane,
      camera.far_plane,
      history_valid ? 1.f : 0.f,
      params.max_history
    );
    ubo.params1 = glm::vec4(
      params.min_alpha,
      params.sigma_depth,
      params.sigma_normal,
      params.sigma_luma
    );
    ubo.screen = glm::vec4(
      1.f / float(std::max(pass_extent.width, 1u)),
      1.f / float(std::max(pass_extent.height, 1u)),
      0.f,
      0.f
    );
    HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
    ctx.push_data(
      SvgfTemporalPush {
        raw_image.image,
        raw_image.sampler,
        depth_image.image,
        depth_image.sampler,
        normal_image.image,
        normal_image.sampler,
        history_color.image,
        history_color.sampler,
        history_moments.image,
        history_moments.sampler,
        history_geo.image,
        history_geo.sampler,
        ubo_address,
      }
    );
    ctx.draw(3);
    state.extent = full_extent;
    state.prev_view_proj = camera.view_proj_unjittered;
    state.active = true;
    return hierro::Ok();
  }

  inline hierro::Status execute_atrous(
    World& world,
    RenderContext& ctx,
    const AtrousImages& images,
    uint32_t step_size,
    bool roughness_weight_mode,
    const SvgfFrameParams& params
  ) {
    const auto& camera = world.resource<FrameCamera>();
    const auto pass_extent = ctx.extent();
    HIERRO_ASSIGN_OR_RETURN(auto color_image, ctx.sampled(images.color));
    HIERRO_ASSIGN_OR_RETURN(auto moments_image, ctx.sampled(images.moments));
    HIERRO_ASSIGN_OR_RETURN(auto depth_image, ctx.sampled(images.depth));
    SampledImage normal_image {};
    if (images.normal != ImageId{}) {
      HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(images.normal));
    }

    SvgfAtrousUbo ubo;
    ubo.inv_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
    ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
    ubo.params0 = glm::vec4(
      camera.near_plane,
      camera.far_plane,
      float(step_size),
      roughness_weight_mode ? 1.f : 0.f
    );
    ubo.params1 = glm::vec4(
      params.sigma_depth,
      params.sigma_normal,
      params.sigma_luma,
      0.f
    );
    ubo.screen = glm::vec4(
      1.f / float(std::max(pass_extent.width, 1u)),
      1.f / float(std::max(pass_extent.height, 1u)),
      0.f,
      0.f
    );
    HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
    ctx.push_data(
      SvgfAtrousPush {
        color_image.image,
        color_image.sampler,
        moments_image.image,
        moments_image.sampler,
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
} // namespace svgf_detail

inline hierro::StatusOr<SvgfOutputs> add_svgf_passes(
  RenderGraph& graph,
  World& world,
  const SvgfConfig& config,
  SvgfState& state,
  const SvgfInputs& inputs,
  std::function<SvgfFrameParams(World&)> params_fn
) {
  SvgfOutputs outputs;
  const auto make_target = [&](std::string_view suffix) {
    const auto id = graph.add_color_target_scaled(config.color_format, config.divisor);
    graph.set_debug_name(
      id,
      "scene." + config.pass_prefix + "." + std::string(suffix)
    );
    return id;
  };

  const auto history_color = make_target("svgf.history_color");
  const auto history_moments = make_target("svgf.history_moments");
  const auto history_geo = make_target("svgf.history_geo");
  graph.export_image(history_color);
  graph.export_image(history_moments);
  graph.export_image(history_geo);
  const auto temp_color = make_target("svgf.temp_color");
  const auto temp_moments = make_target("svgf.temp_moments");
  const auto temp_geo = make_target("svgf.temp_geo");

  auto& temporal = graph.add_pass(config.pass_prefix + "_svgf_temporal");
  temporal.set_phase(inputs.phase);
  temporal.read(inputs.raw, inputs.depth);
  if (inputs.normal != ImageId{}) {
    temporal.read(inputs.normal);
  }
  temporal.read(history_color, history_moments, history_geo);
  temporal.write_color(ColorAttachment { temp_color, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
  temporal.write_color(
    ColorAttachment { temp_moments, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } }
  );
  temporal.write_color(ColorAttachment { temp_geo, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
  HIERRO_RETURN_IF_ERROR(temporal.attach_pipeline(
    config.temporal_shader_path,
    GraphicsPipelineState { .cull_mode = CullMode::eNone }
  ));
  auto* world_ptr = &world;
  auto* state_ptr = &state;
  const svgf_detail::TemporalImages temporal_images {
    .raw = inputs.raw,
    .depth = inputs.depth,
    .normal = inputs.normal,
    .history_color = history_color,
    .history_moments = history_moments,
    .history_geo = history_geo,
  };
  temporal.on_execute(
    [world_ptr, state_ptr, temporal_images, params_fn](
      RenderContext& ctx
    ) -> hierro::Status {
      const auto params = params_fn(*world_ptr);
      return svgf_detail::execute_temporal(*world_ptr, ctx, *state_ptr, temporal_images, params);
    }
  );
  outputs.passes.push_back(temporal.id());

  const auto add_history_copy = [&](std::string_view suffix, ImageId src, ImageId dst) {
    auto& copy =
      graph.add_copy_pass(config.pass_prefix + "_svgf_copy_" + std::string(suffix), src, dst);
    copy.set_phase(inputs.phase);
    outputs.passes.push_back(copy.id());
  };
  add_history_copy("color", temp_color, history_color);
  add_history_copy("moments", temp_moments, history_moments);
  add_history_copy("geo", temp_geo, history_geo);

  std::array<ImageId, 2> atrous_color {
    make_target("svgf.atrous_color.0"),
    make_target("svgf.atrous_color.1"),
  };
  std::array<ImageId, 2> atrous_moments {
    make_target("svgf.atrous_moments.0"),
    make_target("svgf.atrous_moments.1"),
  };

  for (uint32_t i = 0; i < config.atrous_iterations; ++i) {
    const auto src_color = i == 0 ? temp_color : atrous_color[(i - 1) % 2];
    const auto src_moments = i == 0 ? temp_moments : atrous_moments[(i - 1) % 2];
    const auto dst_color = atrous_color[i % 2];
    const auto dst_moments = atrous_moments[i % 2];
    const auto step_size = 1u << i;
    auto& atrous =
      graph.add_pass(config.pass_prefix + "_svgf_atrous_" + std::to_string(i));
    atrous.set_phase(inputs.phase);
    atrous.read(src_color, src_moments, inputs.depth);
    if (inputs.normal != ImageId{}) {
      atrous.read(inputs.normal);
    }
    atrous.write_color(ColorAttachment { dst_color, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } });
    atrous.write_color(
      ColorAttachment { dst_moments, LoadOp::eClear, { 0.f, 0.f, 0.f, 0.f } }
    );
    HIERRO_RETURN_IF_ERROR(atrous.attach_pipeline(
      config.atrous_shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eNone }
    ));
    const svgf_detail::AtrousImages atrous_images {
      .color = src_color,
      .moments = src_moments,
      .depth = inputs.depth,
      .normal = inputs.normal,
    };
    const bool roughness_mode = config.roughness_weight_mode;
    atrous.on_execute(
      [world_ptr, atrous_images, step_size, roughness_mode, params_fn](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto params = params_fn(*world_ptr);
        return svgf_detail::execute_atrous(
          *world_ptr,
          ctx,
          atrous_images,
          step_size,
          roughness_mode,
          params
        );
      }
    );
    outputs.passes.push_back(atrous.id());
  }

  outputs.denoised_color = config.atrous_iterations == 0
    ? temp_color
    : atrous_color[(config.atrous_iterations - 1) % 2];
  return outputs;
}

} // namespace hierro::scene_internal
