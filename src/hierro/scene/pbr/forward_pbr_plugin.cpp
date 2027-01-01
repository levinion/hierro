#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/gpu_culling.hpp"
#include "hierro/scene/internal/pbr_draw_helpers.hpp"
#include "hierro/scene/internal/scene_markers.hpp"
#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

ForwardPbrPlugin::ForwardPbrPlugin(ForwardPbrConfig config) : config_(std::move(config)) {}

std::string_view ForwardPbrPlugin::name() const {
  return "forward_pbr";
}

std::vector<PluginId> ForwardPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status ForwardPbrPlugin::build(App& app) {
  if (app.world().has_resource<MainRendererPluginMarker>()) {
    return hierro::InvalidArgument("a main renderer plugin is already registered");
  }
  app.world().ensure_resource<MainRendererPluginMarker>();
  scene_internal::register_gpu_culling_systems(app);
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    auto* world_ptr = &world;
    const auto* shadow_targets = world.try_resource<ShadowTargets>();
    const size_t shadow_map_count = shadow_targets ? shadow_targets->shadow_maps.size() : 0u;
    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_cascade_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size() && i < shadow_map_count; ++i) {
      const auto shadow = shadow_targets->shadow_maps[i];
      if (shadow == ImageId{}) {
        continue;
      }
      shadow_maps[shadow_cascade_count++] = shadow;
      if (const auto extent = graph.image_extent(shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    const SampleCount actual_samples =
      render->get_renderer().clamp_sample_count(this->config_.samples);
    ImageId color_target = this->config_.target;
    ImageId msaa_color = ImageId{};
    ImageId depth = ImageId{};
    bool apply_tonemap = false;
    if (actual_samples != SampleCount::e1) {
      if (this->config_.hdr_target && color_target == ImageId::swapchain()) {
        color_target = graph.add_color_target(this->config_.hdr_format);
        msaa_color = graph.add_color_target(this->config_.hdr_format, actual_samples);
      } else {
        const Format msaa_format = graph.image_format(color_target);
        msaa_color = graph.add_color_target(msaa_format, actual_samples);
      }
      depth = graph.add_depth_target(Format::eD32Sfloat, actual_samples);
      apply_tonemap = color_target == ImageId::swapchain();
    } else {
      if (this->config_.hdr_target && color_target == ImageId::swapchain()) {
        color_target = graph.add_color_target(this->config_.hdr_format);
      } else {
        apply_tonemap = color_target == ImageId::swapchain();
      }
      if (this->config_.create_depth) {
        depth = graph.add_depth_target(Format::eD32Sfloat);
      }
    }

    auto& pass = graph.add_pass("mesh_render");
    pass.set_phase(render_phases::kMainOpaque);
    if (const auto* clustered_targets = world.try_resource<ClusteredLightTargets>()) {
      if (clustered_targets->grid != BufferId{}) {
        pass.read_buffer(clustered_targets->grid);
      }
      if (clustered_targets->indices != BufferId{}) {
        pass.read_buffer(clustered_targets->indices);
      }
      for (const auto buffer : clustered_targets->light_buffers) {
        if (buffer != BufferId{}) {
          pass.read_buffer(buffer);
        }
      }
    }
    const ImageId pass_color = actual_samples != SampleCount::e1 ? msaa_color : color_target;
    pass.write_color(
      ColorAttachment {
        pass_color,
        LoadOp::eClear,
        this->config_.clear_color,
        actual_samples != SampleCount::e1 ? color_target : ImageId{},
      }
    );
    if (depth != ImageId{}) {
      pass.write(depth).clear_depth(0.f);
    }
    for (uint32_t i = 0; i < shadow_cascade_count; ++i) {
      pass.read(shadow_maps[i]);
    }
    targets.base_hdr_color = color_target;
    targets.hdr_color = color_target;
    targets.main_depth = depth;
    targets.msaa_color = msaa_color;
    targets.main_pass = pass.id();
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.scene_color = color_target;
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .samples = actual_samples,
        .fragment_entry = "fragMain",
      }
    ));
    HIERRO_ASSIGN_OR_RETURN(
      auto* mask_pipeline,
      pass.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .depth_compare = CompareOp::eGreaterOrEqual,
          .samples = actual_samples,
          .fragment_entry = "fragMaskMain",
        }
      )
    );

    auto& phase2 = graph.add_pass("mesh_render_phase2");
    phase2.set_phase(render_phases::kMainOpaque);
    targets.main_phase2_pass = phase2.id();
    phase2.write_color(
      ColorAttachment {
        pass_color,
        LoadOp::eLoad,
        this->config_.clear_color,
        actual_samples != SampleCount::e1 ? color_target : ImageId{},
      }
    );
    if (depth != ImageId{}) {
      phase2.write_depth(DepthAttachment { depth, LoadOp::eLoad, 0.f, 0 });
    }
    HIERRO_RETURN_IF_ERROR(phase2.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .samples = actual_samples,
        .fragment_entry = "fragMain",
      }
    ));
    HIERRO_ASSIGN_OR_RETURN(
      auto* phase2_mask_pipeline,
      phase2.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .depth_compare = CompareOp::eGreaterOrEqual,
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
       pass_pipeline = pass.pipeline,
       mask_pipeline,
       phase2_pipeline = phase2.pipeline,
       phase2_mask_pipeline](RenderContext& ctx, bool phase2) -> hierro::Status {
      const auto& visible_draws = world_ptr->resource<VisibleDraws>();
      const auto* draws = world_ptr->try_resource<FrameDraws>();
      if (!draws) {
        return hierro::Ok();
      }
      const auto shadows = std::span<const ImageId>(shadow_maps.data(), shadow_cascade_count);
      const auto resolutions =
        std::span<const uint32_t>(shadow_resolutions.data(), shadow_cascade_count);
      return scene_internal::draw_forward_pbr(
        ctx,
        *world_ptr,
        world_ptr->resource<FrameCamera>(),
        phase2 ? phase2_pipeline : pass_pipeline,
        phase2 ? phase2_mask_pipeline : mask_pipeline,
        nullptr,
        scene_internal::ForwardPbrDrawOptions {
          .draws = draws->items,
          .indices = &visible_draws.visible,
          .cull_frustum = false,
          .filter_layers = false,
          .draw_transparent = false,
          .apply_tonemap = apply_tonemap,
          .use_clustered_lights = true,
          .use_gpu_driven = true,
          .gpu_phase2 = phase2,
          .use_all_draws = false,
          .shadow_maps = shadows,
          .shadow_resolutions = resolutions,
        }
      );
    };

    pass.on_execute([draw_mesh](RenderContext& ctx) -> hierro::Status {
      return draw_mesh(ctx, false);
    });
    phase2.on_execute([draw_mesh](RenderContext& ctx) -> hierro::Status {
      return draw_mesh(ctx, true);
    });
    HIERRO_RETURN_IF_ERROR(scene_internal::setup_gpu_culling(world, graph, targets));
    return hierro::Ok();
  }).in_set<render_startup_sets::MainRenderer>();
  return hierro::Ok();
}

} // namespace hierro
