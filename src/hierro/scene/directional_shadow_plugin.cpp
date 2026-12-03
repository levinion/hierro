#include "hierro/scene/directional_shadow_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/scene_render_resources.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <utility>

namespace hierro {

DirectionalShadowPlugin::DirectionalShadowPlugin(DirectionalShadowConfig config) :
  config_(std::move(config)) {}

std::string_view DirectionalShadowPlugin::name() const {
  return "directional_shadow";
}

std::optional<std::string_view> DirectionalShadowPlugin::slot() const {
  return "shadow_provider";
}

std::vector<PluginId> DirectionalShadowPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status DirectionalShadowPlugin::build(App& app) {
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    const uint32_t resolution = std::max(1u, this->config_.resolution);
    auto shadow_map = graph.add_depth_target(Format::eD32Sfloat, { resolution, resolution });
    graph.bind_image(this->config_.output_name, shadow_map);

    auto& shadow_pass = graph.add_pass("mesh_shadow");
    shadow_pass.write_depth(DepthAttachment { shadow_map, LoadOp::eClear, 1.f, 0 });
    RETURN_IF_ERROR(shadow_pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState { .cull_mode = CullMode::eBack, .fragment_entry = "" }
    ));
    shadow_pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      const auto& frame = world_ptr->resource<FrameSceneData>();
      if (!frame.cast_shadows) {
        return hierro::Ok();
      }
      for (const auto& draw : frame.draws) {
        detail::SceneShadowUbo ubo { draw.model, frame.light_view_proj };
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(detail::SceneMeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
        ctx.draw(draw.mesh.index_count);
      }
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
