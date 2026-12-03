#include "hierro/scene/mesh_render_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include "hierro/renderer/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(16) MeshUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    uint32_t has_albedo = 0;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t padding = 0;
  };

  static_assert(sizeof(MeshUbo) == 256);

  struct MeshPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  glm::vec4 normalized_light_direction(const glm::vec3& direction) {
    const float length_sq = glm::dot(direction, direction);
    const glm::vec3 value =
      length_sq > 0.000001f ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
    return glm::vec4(value, 0.f);
  }
} // namespace

MeshRenderPlugin::MeshRenderPlugin(MeshRenderConfig config) : config_(std::move(config)) {}

std::string_view MeshRenderPlugin::name() const {
  return "mesh_render";
}

hierro::Status MeshRenderPlugin::build(App& app) {
  if (!app.has_plugin<ScenePlugin>()) {
    app.add_plugin<ScenePlugin>();
  }

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& pass = graph.add_pass("mesh_render");
    pass.write_color(
      ColorAttachment { this->config_.target, LoadOp::eClear, this->config_.clear_color }
    );
    if (this->config_.create_depth) {
      pass.write(graph.add_depth_target(Format::eD32Sfloat));
    }
    RETURN_IF_ERROR(pass.attach_pipeline(this->config_.shader_path));

    auto* world_ptr = &world;
    pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      const auto& frame = world_ptr->resource<FrameSceneData>();
      for (const auto& draw : frame.draws) {
        MeshUbo ubo;
        ubo.model = draw.model;
        ubo.view = frame.view;
        ubo.proj = frame.proj;
        ubo.base_color = draw.base_color;
        ubo.light_dir = normalized_light_direction(frame.light_dir);
        ubo.light_color = glm::vec4(frame.light_color * frame.light_intensity, 1.f);
        ubo.has_albedo =
          draw.albedo.image != UINT32_MAX && draw.albedo.sampler != UINT32_MAX ? 1u : 0u;
        ubo.albedo_tex = draw.albedo.image;
        ubo.albedo_samp = draw.albedo.sampler;
        ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
        ctx.push_data(MeshPush { draw.mesh.verts, draw.mesh.indices, ubo_address });
        ctx.draw(draw.mesh.index_count);
      }
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
