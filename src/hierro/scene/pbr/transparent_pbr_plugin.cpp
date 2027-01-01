#include "hierro/scene/pbr/transparent_pbr_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/base/debug_panel.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include "hierro/scene/internal/pbr_ubo.hpp"
#include "hierro/scene/pbr/cluster_light.hpp"
#include "hierro/scene/pbr/shadow_cascades.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_startup_sets.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {

TransparentPbrPlugin::TransparentPbrPlugin(TransparentPbrConfig config) :
  config_(std::move(config)) {}

std::string_view TransparentPbrPlugin::name() const {
  return "transparent_pbr";
}

std::vector<PluginId> TransparentPbrPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status TransparentPbrPlugin::build(App& app) {
  app.world().ensure_resource<TransparentPbrSettings>();
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(
      world,
      "Transparent Objects",
      129,
      false,
      [](World& w, DebugUi& ui) {
        auto* settings = w.try_resource<TransparentPbrSettings>();
        if (!settings) {
          return;
        }
        ui.checkbox("Enabled", settings->enabled);
      }
    );
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    const auto color_target = targets.base_hdr_color;
    if (color_target == ImageId{}) {
      return hierro::Ok();
    }
    const auto depth_target = targets.main_depth;
    const auto msaa_target = targets.msaa_color;
    const ImageId color_attachment =
      msaa_target != ImageId{} ? msaa_target : color_target;
    const ImageId resolve_target =
      msaa_target != ImageId{} ? color_target : ImageId{};
    const SampleCount samples =
      msaa_target != ImageId{} ? graph.image_samples(msaa_target) : SampleCount::e1;
    const bool apply_tonemap = color_target == ImageId::swapchain();

    const auto* shadow_targets = world.try_resource<ShadowTargets>();
    const size_t shadow_map_count = shadow_targets ? shadow_targets->shadow_maps.size() : 0u;
    std::array<ImageId, 4> shadow_maps {};
    std::array<uint32_t, 4> shadow_resolutions { 2048, 2048, 2048, 2048 };
    uint32_t shadow_count = 0;
    for (uint32_t i = 0; i < shadow_maps.size() && i < shadow_map_count; ++i) {
      const auto shadow = shadow_targets->shadow_maps[i];
      if (shadow == ImageId{}) {
        continue;
      }
      shadow_maps[shadow_count++] = shadow;
      if (const auto extent = graph.image_extent(shadow); extent && extent->width > 0) {
        shadow_resolutions[i] = extent->width;
      }
    }

    auto& pass = graph.add_pass("transparent_pbr");
    pass.set_phase(render_phases::kTransparent);
    pass.write_color(ColorAttachment { color_attachment, LoadOp::eLoad, {}, resolve_target });
    if (depth_target != ImageId{}) {
      pass.write_depth(DepthAttachment { depth_target, LoadOp::eLoad, 0.f, 0 });
    }
    for (uint32_t i = 0; i < shadow_count; ++i) {
      pass.read(shadow_maps[i]);
    }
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

    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .depth_compare = CompareOp::eGreaterOrEqual,
        .depth_test = depth_target != ImageId{},
        .depth_write = false,
        .blend = BlendMode::eAlpha,
        .samples = samples,
        .fragment_entry = "fragMain",
      }
    ));

    auto* world_ptr = &world;
    pass.on_execute(
      [world_ptr, shadow_maps, shadow_count, shadow_resolutions, apply_tonemap](
        RenderContext& ctx
      ) -> hierro::Status {
        const auto& camera = world_ptr->resource<FrameCamera>();
        const auto& lights = world_ptr->resource<FrameLights>();
        const auto& draws = world_ptr->resource<FrameDraws>();
        const auto& visible_draws = world_ptr->resource<VisibleDraws>();
        const auto& environment = world_ptr->resource<Environment>();
        const auto& environment_map = world_ptr->resource<FrameEnvironmentMap>();
        const auto* cascades = world_ptr->try_resource<FrameShadowCascades>();
        const auto* settings = world_ptr->try_resource<TransparentPbrSettings>();
        if (settings && !settings->enabled) {
          return hierro::Ok();
        }

        std::vector<uint32_t> transparent;
        transparent.reserve(visible_draws.visible.size());
        for (const uint32_t draw_index : visible_draws.visible) {
          if (
            draw_index < draws.items.size()
            && draws.items[draw_index].alpha_mode == AlphaMode::Blend
          ) {
            transparent.push_back(draw_index);
          }
        }
        if (transparent.empty()) {
          return hierro::Ok();
        }
        std::sort(
          transparent.begin(),
          transparent.end(),
          [&draws, &camera](uint32_t lhs, uint32_t rhs) {
            const glm::vec3 a = glm::vec3(draws.items[lhs].model[3]) - camera.camera_pos;
            const glm::vec3 b = glm::vec3(draws.items[rhs].model[3]) - camera.camera_pos;
            return glm::dot(a, a) > glm::dot(b, b);
          }
        );

        std::array<SampledImage, 4> shadows {};
        for (uint32_t i = 0; i < shadow_count; ++i) {
          HIERRO_ASSIGN_OR_RETURN(shadows[i], ctx.sampled(shadow_maps[i]));
        }
        const uint32_t active_cascades = cascades && lights.cast_shadows
          ? std::min(shadow_count, static_cast<uint32_t>(cascades->count))
          : 0u;
        const auto* clustered = world_ptr->try_resource<FrameClusteredLights>();
        const auto cluster = scene_internal::make_cluster_push(clustered);
        GpuAddress draw_table = 0;
        uint32_t table_count = 0;
        HIERRO_RETURN_IF_ERROR(scene_internal::prepare_gpu_scene_draws(
          ctx,
          *world_ptr,
          draws.items,
          false,
          draw_table,
          table_count
        ));
        if (table_count == 0) {
          return hierro::Ok();
        }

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
        HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));

        ctx.push_data(
          scene_internal::SceneMeshPush { draw_table, frame_address, cluster }
        );
        for (const uint32_t draw_index : transparent) {
          const auto& draw = draws.items[draw_index];
          ctx.draw(draw.mesh.index_count, 1u, 0u, draw_index);
        }
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  })
    .in_set<scene_startup_sets::Transparent>()
    .in_set<scene_startup_sets::TransparentDraw>();
  return hierro::Ok();
}

} // namespace hierro
