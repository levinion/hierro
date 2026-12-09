#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

ForwardPbrPlugin::ForwardPbrPlugin(ForwardPbrConfig config) : config_(std::move(config)) {}

std::string_view ForwardPbrPlugin::name() const {
  return "forward_pbr";
}

std::optional<std::string_view> ForwardPbrPlugin::slot() const {
  return "main_renderer";
}

std::vector<PluginId> ForwardPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> ForwardPbrPlugin::after_slots() const {
  return { "shadow_provider", "light_culling" };
}

hierro::Status ForwardPbrPlugin::build(App& app) {
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_cascade_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size(); ++i) {
      const auto shadow =
        graph.find_image(this->config_.shadow_input_prefix + "." + std::to_string(i));
      if (!shadow) {
        continue;
      }
      shadow_maps[shadow_cascade_count++] = *shadow;
      if (const auto extent = graph.image_extent(*shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    const SampleCount actual_samples =
      render->get_renderer().clamp_sample_count(this->config_.samples);
    ImageId color_target = this->config_.target;
    ImageId msaa_color = INVALID_IMAGE_ID;
    ImageId depth = INVALID_IMAGE_ID;
    bool apply_tonemap = false;
    if (actual_samples != SampleCount::e1) {
      if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
        color_target = graph.add_color_target(this->config_.hdr_format);
        msaa_color = graph.add_color_target(this->config_.hdr_format, actual_samples);
      } else {
        const Format msaa_format = graph.image_format(color_target);
        msaa_color = graph.add_color_target(msaa_format, actual_samples);
      }
      depth = graph.add_depth_target(Format::eD32Sfloat, actual_samples);
      apply_tonemap = color_target == SWAPCHAIN_ID;
    } else {
      if (this->config_.hdr_target && color_target == SWAPCHAIN_ID) {
        color_target = graph.add_color_target(this->config_.hdr_format);
      } else {
        apply_tonemap = color_target == SWAPCHAIN_ID;
      }
      if (this->config_.create_depth) {
        depth = graph.add_depth_target(Format::eD32Sfloat);
      }
    }

    auto& pass = graph.add_pass("mesh_render");
    pass.set_phase(render_phases::kMainOpaque);
    const std::array<std::string_view, 5> cluster_buffer_names { "scene.cluster_grid",
                                                                 "scene.cluster_indices",
                                                                 "scene.cluster_lights.0",
                                                                 "scene.cluster_lights.1",
                                                                 "scene.cluster_lights.2" };
    for (const auto name : cluster_buffer_names) {
      if (const auto buffer = graph.find_buffer(name)) {
        pass.read_buffer(*buffer);
      }
    }
    const ImageId pass_color = actual_samples != SampleCount::e1 ? msaa_color : color_target;
    pass.write_color(
      ColorAttachment {
        pass_color,
        LoadOp::eClear,
        this->config_.clear_color,
        actual_samples != SampleCount::e1 ? color_target : INVALID_IMAGE_ID,
      }
    );
    if (depth != INVALID_IMAGE_ID) {
      pass.write(depth);
    }
    for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
      pass.read(shadow_maps[i]);
    }
    graph.bind_image(this->config_.color_output_name, color_target);
    if (depth != INVALID_IMAGE_ID) {
      graph.bind_image(this->config_.depth_output_name, depth);
    }
    if (msaa_color != INVALID_IMAGE_ID) {
      graph.bind_image(std::string(graph_slots::kMsaaColor), msaa_color);
    }
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .samples = actual_samples,
        .fragment_entry = "fragMain",
      }
    ));
    ASSIGN_OR_RETURN(
      auto* mask_pipeline,
      pass.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .samples = actual_samples,
          .fragment_entry = "fragMaskMain",
        }
      )
    );

    auto& phase2 = graph.add_pass("mesh_render_phase2");
    phase2.set_phase(render_phases::kMainOpaque);
    phase2.write_color(
      ColorAttachment {
        pass_color,
        LoadOp::eLoad,
        this->config_.clear_color,
        actual_samples != SampleCount::e1 ? color_target : INVALID_IMAGE_ID,
      }
    );
    if (depth != INVALID_IMAGE_ID) {
      phase2.write_depth(DepthAttachment { depth, LoadOp::eLoad, 1.f, 0 });
    }
    RETURN_IF_ERROR(phase2.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .samples = actual_samples,
        .fragment_entry = "fragMain",
      }
    ));
    ASSIGN_OR_RETURN(
      auto* phase2_mask_pipeline,
      phase2.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .samples = actual_samples,
          .fragment_entry = "fragMaskMain",
        }
      )
    );
    phase2.set_enabled(false);

    const auto draw_mesh =
      [world_ptr,
       shadow_maps,
       shadow_cascade_count,
       shadow_resolutions,
       apply_tonemap,
       mask_pipeline,
       phase2_mask_pipeline](RenderContext& ctx, bool phase2) -> hierro::Status {
      const auto& camera = world_ptr->resource<FrameCamera>();
      const auto& lights = world_ptr->resource<FrameLights>();
      const auto& draws = world_ptr->resource<FrameDraws>();
      const auto& visible_draws = world_ptr->resource<VisibleDraws>();
      const auto& environment = world_ptr->resource<Environment>();
      const auto& environment_map = world_ptr->resource<FrameEnvironmentMap>();
      const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
      const auto* indirect = world_ptr->try_resource<GpuIndirectDraws>();
      const bool use_indirect = indirect && indirect->active && indirect->max_draws > 0;
      const Buffer* commands = nullptr;
      if (use_indirect) {
        commands = phase2 ? indirect->phase2_commands : indirect->phase1_commands;
      }
      if (phase2 && !commands) {
        return hierro::Ok();
      }
      std::array<SampledImage, 4> shadows {};
      for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
        ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
      }
      const uint32_t active_cascades =
        cascades && lights.cast_shadows ? std::min(shadow_cascade_count, cascades->count) : 0u;

      const auto* clustered = world_ptr->try_resource<FrameClusteredLights>();
      const auto cluster = scene_internal::make_cluster_push(clustered);
      scene_internal::SceneFrameUbo frame;
      scene_internal::fill_scene_frame_ubo(
        frame,
        camera,
        lights,
        environment,
        environment_map,
        cascades,
        active_cascades,
        shadow_resolutions,
        shadows,
        apply_tonemap
      );
      ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));

      const auto draw_batch = [&](bool masked) -> hierro::Status {
        for (const uint32_t draw_index : visible_draws.visible) {
          if (draw_index >= draws.items.size()) {
            continue;
          }
          const auto& draw = draws.items[draw_index];
          if (
            draw.alpha_mode == AlphaMode::Blend || (draw.alpha_mode == AlphaMode::Mask) != masked
          ) {
            continue;
          }
          ASSIGN_OR_RETURN(
            auto joint_matrices_address,
            scene_internal::upload_joint_matrices(ctx, draw)
          );
          const auto draw_ubo = scene_internal::make_scene_draw_ubo(draw, joint_matrices_address);
          ASSIGN_OR_RETURN(auto draw_address, ctx.upload_transient(draw_ubo));
          ctx.push_data(
            scene_internal::SceneMeshPush {
              draw.mesh.verts,
              draw.mesh.indices,
              frame_address,
              draw_address,
              cluster,
            }
          );
          if (commands && draw_index < indirect->max_draws) {
            ctx.draw_indirect(*commands, uint64_t(draw_index) * sizeof(DrawIndirectCommand), 1);
          } else if (!phase2) {
            ctx.draw(draw.mesh.index_count);
          }
        }
        return hierro::Ok();
      };

      RETURN_IF_ERROR(draw_batch(false));
      bool has_masked = false;
      for (const uint32_t draw_index : visible_draws.visible) {
        if (
          draw_index < draws.items.size() && draws.items[draw_index].alpha_mode == AlphaMode::Mask
        ) {
          has_masked = true;
          break;
        }
      }
      if (has_masked) {
        RETURN_IF_ERROR(ctx.bind_pipeline(phase2 ? phase2_mask_pipeline : mask_pipeline));
        RETURN_IF_ERROR(draw_batch(true));
      }
      return hierro::Ok();
    };

    pass.on_execute([draw_mesh](RenderContext& ctx) -> hierro::Status {
      return draw_mesh(ctx, false);
    });
    phase2.on_execute([draw_mesh](RenderContext& ctx) -> hierro::Status {
      return draw_mesh(ctx, true);
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
