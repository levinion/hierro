#include "hierro/scene/pbr/secondary_camera_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/pbr_draw_helpers.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <array>
#include <string>
#include <utility>

namespace hierro {
namespace {
  const FrameCamera* find_view(const FrameViews& views, std::string_view image_name) {
    for (const auto& view : views.views) {
      if (view.target.kind == CameraTargetKind::Image && view.target.image_name == image_name) {
        return &view;
      }
    }
    return nullptr;
  }

  hierro::Status attach_secondary_camera_pbr_pass(
    World& world,
    RenderGraph& graph,
    const SecondaryCameraConfig& config,
    const SecondaryCameraTargetSpec& spec,
    ImageId color,
    ImageId depth,
    const std::array<ImageId, 4>& shadow_maps,
    uint32_t shadow_count,
    const std::array<uint32_t, 4>& shadow_resolutions
  ) {
    auto* world_ptr = &world;
    auto& pass = graph.add_pass("secondary_cam_" + spec.image_name);
    pass.set_phase(render_phases::kMainOpaque);
    for (uint32_t i = 0; i < shadow_count; ++i) {
      pass.read(shadow_maps[i]);
    }
    pass.write_color(ColorAttachment { color, LoadOp::eClear, { 0.04f, 0.05f, 0.08f, 1.f } });
    pass.write_depth(DepthAttachment { depth, LoadOp::eClear, 0.f, 0 });
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      config.mesh_shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eBack,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .fragment_entry = "fragMain",
      }
    ));
    HIERRO_ASSIGN_OR_RETURN(
      auto* mask_pipeline,
      pass.create_pipeline(
        config.mesh_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eBack,
          .depth_compare = CompareOp::eGreaterOrEqual,
          .fragment_entry = "fragMaskMain",
        }
      )
    );
    HIERRO_ASSIGN_OR_RETURN(
      auto* blend_pipeline,
      pass.create_pipeline(
        config.mesh_shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_compare = CompareOp::eGreaterOrEqual,
          .depth_write = false,
          .blend = BlendMode::eAlpha,
          .fragment_entry = "fragMain",
        }
      )
    );

    pass.on_execute(
      [world_ptr,
       image_name = spec.image_name,
       shadow_maps,
       shadow_count,
       shadow_resolutions,
       pass_pipeline = pass.pipeline,
       mask_pipeline,
       blend_pipeline](RenderContext& ctx) -> hierro::Status {
        const auto* views = world_ptr->try_resource<FrameViews>();
        const auto* draws = world_ptr->try_resource<FrameDraws>();
        if (!views || !draws) {
          return hierro::Ok();
        }
        const auto* view = find_view(*views, image_name);
        if (!view) {
          return hierro::Ok();
        }
        return scene_internal::draw_forward_pbr(
          ctx,
          *world_ptr,
          *view,
          pass_pipeline,
          mask_pipeline,
          blend_pipeline,
          scene_internal::ForwardPbrDrawOptions {
            .draws = draws->all_items,
            .indices = nullptr,
            .cull_frustum = true,
            .filter_layers = true,
            .draw_transparent = true,
            .apply_tonemap = false,
            .use_clustered_lights = false,
            .use_gpu_driven = false,
            .gpu_phase2 = false,
            .use_all_draws = true,
            .shadow_maps = std::span<const ImageId>(shadow_maps.data(), shadow_count),
            .shadow_resolutions =
              std::span<const uint32_t>(shadow_resolutions.data(), shadow_count),
          }
        );
      }
    );
    return hierro::Ok();
  }

  hierro::Status attach_secondary_camera_skybox_pass(
    World& world,
    RenderGraph& graph,
    const SecondaryCameraConfig& config,
    const SecondaryCameraTargetSpec& spec,
    ImageId color,
    ImageId depth
  ) {
    auto* world_ptr = &world;
    auto& skybox = graph.add_pass("secondary_sky_" + spec.image_name);
    skybox.set_phase(render_phases::kSkybox);
    skybox.write_color(ColorAttachment { color, LoadOp::eLoad, {} });
    skybox.write_depth(DepthAttachment { depth, LoadOp::eLoad, 0.f, 0 });
    HIERRO_RETURN_IF_ERROR(skybox.attach_pipeline(
      config.skybox_shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .depth_test = true,
        .depth_write = false,
      }
    ));
    skybox.on_execute(
      [world_ptr, image_name = spec.image_name](RenderContext& ctx) -> hierro::Status {
        const auto* views = world_ptr->try_resource<FrameViews>();
        if (!views) {
          return hierro::Ok();
        }
        const auto* view = find_view(*views, image_name);
        if (!view) {
          return hierro::Ok();
        }
        return scene_internal::draw_skybox(ctx, *world_ptr, *view, false);
      }
    );
    return hierro::Ok();
  }

  hierro::Status setup_secondary_camera_target(
    World& world,
    RenderGraph& graph,
    RenderOutputs& outputs,
    SecondaryCameraTargets& secondary_targets,
    const SecondaryCameraConfig& config,
    const ShadowTargets* shadow_targets,
    size_t shadow_map_count,
    const SecondaryCameraTargetSpec& spec
  ) {
    if (spec.image_name.empty()) {
      return hierro::Ok();
    }
    const auto color = graph.add_color_target(spec.format, spec.extent);
    const auto depth = graph.add_depth_target(Format::eD32Sfloat, spec.extent);
    graph.set_debug_name(color, spec.image_name);
    graph.export_image(color);
    secondary_targets.targets.push_back(SecondaryCameraTarget { spec.image_name, color });
    outputs.ui_readable_images.push_back(color);

    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size() && i < shadow_map_count; ++i) {
      const auto shadow = shadow_targets->shadow_maps[i];
      if (shadow == ImageId {}) {
        continue;
      }
      shadow_maps[shadow_count++] = shadow;
      if (const auto extent = graph.image_extent(shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    HIERRO_RETURN_IF_ERROR(attach_secondary_camera_pbr_pass(
      world,
      graph,
      config,
      spec,
      color,
      depth,
      shadow_maps,
      shadow_count,
      shadow_resolutions
    ));
    if (!spec.draw_skybox) {
      return hierro::Ok();
    }
    return attach_secondary_camera_skybox_pass(world, graph, config, spec, color, depth);
  }

  hierro::Status setup_secondary_cameras(World& world, const SecondaryCameraConfig& config) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const auto* shadow_targets = world.try_resource<ShadowTargets>();
    const size_t shadow_map_count = shadow_targets ? shadow_targets->shadow_maps.size() : 0u;
    auto& secondary_targets = world.ensure_resource<SecondaryCameraTargets>();
    secondary_targets.targets.clear();
    auto& outputs = world.ensure_resource<RenderOutputs>();
    for (const auto& spec : config.targets) {
      HIERRO_RETURN_IF_ERROR(setup_secondary_camera_target(
        world,
        graph,
        outputs,
        secondary_targets,
        config,
        shadow_targets,
        shadow_map_count,
        spec
      ));
    }
    return hierro::Ok();
  }
} // namespace

SecondaryCameraPlugin::SecondaryCameraPlugin(SecondaryCameraConfig config) :
  config_(std::move(config)) {}

std::string_view SecondaryCameraPlugin::name() const {
  return "secondary_camera";
}

std::vector<PluginId> SecondaryCameraPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status SecondaryCameraPlugin::build(App& app) {
  app
    .add_system(
      Stage::Startup,
      [this](World& world) -> hierro::Status {
        return setup_secondary_cameras(world, this->config_);
      }
    )
    .in_set<render_startup_sets::Prepare>()
    .after<ShadowSetupSet>();
  return hierro::Ok();
}

} // namespace hierro
