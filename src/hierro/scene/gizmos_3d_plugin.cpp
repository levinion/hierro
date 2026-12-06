#include "hierro/scene/gizmos_3d_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

namespace hierro {
namespace {
  struct Gizmo3dFrameUbo {
    glm::mat4 view_proj { 1.f };
  };

  struct Gizmo3dPush {
    GpuAddress vertices = 0;
    GpuAddress frame = 0;
  };
} // namespace

void Gizmos3d::line(glm::vec3 a, glm::vec3 b, glm::vec4 color) {
  this->vertices.push_back(Gizmo3dVertex { a, 0.f, color });
  this->vertices.push_back(Gizmo3dVertex { b, 0.f, color });
}

void Gizmos3d::ray(glm::vec3 origin, glm::vec3 dir, float length, glm::vec4 color) {
  const float magnitude = glm::length(dir);
  if (magnitude > 1e-6f) {
    this->line(origin, origin + dir / magnitude * length, color);
  }
}

void Gizmos3d::aabb(glm::vec3 min_p, glm::vec3 max_p, glm::vec4 color) {
  const glm::vec3 corners[8] = {
    { min_p.x, min_p.y, min_p.z }, { max_p.x, min_p.y, min_p.z }, { max_p.x, max_p.y, min_p.z },
    { min_p.x, max_p.y, min_p.z }, { min_p.x, min_p.y, max_p.z }, { max_p.x, min_p.y, max_p.z },
    { max_p.x, max_p.y, max_p.z }, { min_p.x, max_p.y, max_p.z },
  };
  const uint32_t edges[12][2] = {
    { 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 }, { 4, 5 }, { 5, 6 },
    { 6, 7 }, { 7, 4 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
  };
  for (const auto& edge : edges) {
    this->line(corners[edge[0]], corners[edge[1]], color);
  }
}

void Gizmos3d::sphere(glm::vec3 center, float radius, glm::vec4 color, uint32_t segments) {
  segments = std::max(segments, 3u);
  for (uint32_t axis = 0; axis < 3; ++axis) {
    glm::vec3 previous {};
    for (uint32_t i = 0; i <= segments; ++i) {
      const float angle = float(i) / float(segments) * 6.28318530718f;
      const float c = std::cos(angle) * radius;
      const float s = std::sin(angle) * radius;
      glm::vec3 current = center;
      if (axis == 0) {
        current += glm::vec3(c, s, 0.f);
      } else if (axis == 1) {
        current += glm::vec3(c, 0.f, s);
      } else {
        current += glm::vec3(0.f, c, s);
      }
      if (i > 0) {
        this->line(previous, current, color);
      }
      previous = current;
    }
  }
}

void Gizmos3d::axes(glm::vec3 origin, float length) {
  this->line(origin, origin + glm::vec3(length, 0.f, 0.f), { 1.f, 0.2f, 0.2f, 1.f });
  this->line(origin, origin + glm::vec3(0.f, length, 0.f), { 0.2f, 1.f, 0.2f, 1.f });
  this->line(origin, origin + glm::vec3(0.f, 0.f, length), { 0.2f, 0.4f, 1.f, 1.f });
}

void Gizmos3d::grid(glm::vec3 origin, int half_extents, float spacing, glm::vec4 color) {
  for (int i = -half_extents; i <= half_extents; ++i) {
    const float offset = float(i) * spacing;
    const float extent = float(half_extents) * spacing;
    this->line(
      { origin.x - extent, origin.y, origin.z + offset },
      { origin.x + extent, origin.y, origin.z + offset },
      color
    );
    this->line(
      { origin.x + offset, origin.y, origin.z - extent },
      { origin.x + offset, origin.y, origin.z + extent },
      color
    );
  }
}

Gizmos3dPlugin::Gizmos3dPlugin(Gizmos3dConfig config) : config_(std::move(config)) {}

std::string_view Gizmos3dPlugin::name() const {
  return "gizmos_3d";
}

std::vector<PluginId> Gizmos3dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

std::vector<std::string_view> Gizmos3dPlugin::after_slots() const {
  return { "main_renderer", "skybox", "transparent_renderer" };
}

hierro::Status Gizmos3dPlugin::build(App& app) {
  app.world().ensure_resource<Gizmos3d>();
  app.add_system(Stage::First, [](World& world) {
    world.ensure_resource<Gizmos3d>().vertices.clear();
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const auto color_target = graph.find_image(this->config_.color_target_name);
    const auto depth_target = graph.find_image(this->config_.depth_target_name);
    if (!color_target || !depth_target) {
      graph.add_diagnostic("gizmos_3d skipped: missing scene targets");
      return hierro::Ok();
    }
    const auto msaa_color = graph.find_image(std::string(graph_slots::kMsaaColor));
    auto& pass = graph.add_pass("gizmos_3d");
    for (const std::string_view predecessor_name : {
           "mesh_render",
           "mesh_render_phase2",
           "deferred_lighting",
           "transparent_pbr",
           "mesh_skybox",
         }) {
      if (auto* predecessor = graph.find_pass(std::string(predecessor_name)); predecessor) {
        pass.after(*predecessor);
      }
    }
    if (msaa_color) {
      pass.write_color(ColorAttachment { *msaa_color, LoadOp::eLoad, {}, *color_target });
    } else if (*color_target == SWAPCHAIN_ID) {
      pass.write_color(ColorAttachment { SWAPCHAIN_ID, LoadOp::eLoad, {} });
    } else {
      pass.write_color(ColorAttachment { *color_target, LoadOp::eLoad, {} });
    }
    pass.write_depth(DepthAttachment { *depth_target, LoadOp::eLoad, 1.f, 0 });
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .topology = PrimitiveTopology::eLineList,
        .depth_compare = CompareOp::eLessOrEqual,
        .depth_test = true,
        .depth_write = false,
        .blend = BlendMode::eAlpha,
        .samples = msaa_color ? graph.image_samples(*msaa_color) : SampleCount::e1,
      }
    ));
    auto* world_ptr = &world;
    pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      const auto* gizmos = world_ptr->try_resource<Gizmos3d>();
      if (!gizmos || gizmos->vertices.empty()) {
        return hierro::Ok();
      }
      const auto& camera = world_ptr->resource<FrameCamera>();
      if (!camera.valid) {
        return hierro::Ok();
      }
      Gizmo3dFrameUbo frame;
      frame.view_proj = camera.proj_unjittered * camera.view;
      ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
      ASSIGN_OR_RETURN(
        auto vertices_address,
        ctx.upload_transient(
          gizmos->vertices.data(),
          gizmos->vertices.size() * sizeof(Gizmo3dVertex),
          16
        )
      );
      ctx.push_data(Gizmo3dPush { vertices_address, frame_address });
      ctx.draw(static_cast<uint32_t>(gizmos->vertices.size()));
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
