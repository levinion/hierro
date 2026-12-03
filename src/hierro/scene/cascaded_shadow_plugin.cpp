#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_render_resources.hpp"
#include <algorithm>
#include <utility>

namespace hierro {

CascadedShadowPlugin::CascadedShadowPlugin(CascadedShadowConfig config) :
  config_(std::move(config)) {}

std::string_view CascadedShadowPlugin::name() const {
  return "cascaded_shadow";
}

std::optional<std::string_view> CascadedShadowPlugin::slot() const {
  return "shadow_provider";
}

std::vector<PluginId> CascadedShadowPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status CascadedShadowPlugin::build(App& app) {
  CascadedShadowSettings settings;
  settings.cascade_count = std::clamp(this->config_.cascade_count, 1u, 4u);
  settings.split_lambda = std::clamp(this->config_.split_lambda, 0.f, 1.f);
  settings.max_distance = std::max(this->config_.max_distance, 0.1f);
  settings.cascade_blend = std::clamp(this->config_.cascade_blend, 0.f, 0.3f);
  settings.debug_cascades = this->config_.debug_cascades;
  app.world().ensure_resource<CascadedShadowSettings>(settings);

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    const uint32_t count = std::clamp(this->config_.cascade_count, 1u, 4u);
    const uint32_t resolution = std::max(1u, this->config_.resolution);
    for (uint32_t i = 0; i < count; ++i) {
      auto shadow_map = graph.add_depth_target(Format::eD32Sfloat, { resolution, resolution });
      graph.bind_image(this->config_.output_prefix + "." + std::to_string(i), shadow_map);
      auto& shadow_pass = graph.add_pass("mesh_shadow_" + std::to_string(i));
      shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
      RETURN_IF_ERROR(shadow_pass.attach_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eBack, .fragment_entry = "" }
      ));
      shadow_pass.on_execute([world_ptr, i](RenderContext& ctx) -> hierro::Status {
        const auto& frame = world_ptr->resource<FrameSceneData>();
        if (!frame.cast_shadows || i >= frame.shadow_cascade_count) {
          return hierro::Ok();
        }
        for (const auto& draw : frame.draws) {
          detail::SceneShadowUbo ubo { draw.model, frame.cascade_view_proj[i] };
          ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
          ctx.push_data(detail::SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
          ctx.draw(draw.mesh.index_count);
        }
        return hierro::Ok();
      });
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
