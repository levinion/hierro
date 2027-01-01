#include "hierro/scene2d/gizmos_2d_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <utility>
#include "hierro/scene2d/render_targets_2d.hpp"

namespace hierro {
namespace {
  struct alignas(16) Gizmo2dFrameUbo {
    glm::mat4 view_proj { 1.f };
  };

  struct Gizmo2dPush {
    GpuAddress vertices = 0;
    GpuAddress frame = 0;
  };
} // namespace

void Gizmos2d::line(glm::vec2 a, glm::vec2 b, glm::vec4 color) {
  this->vertices.push_back(Gizmo2dVertex { a, {}, color });
  this->vertices.push_back(Gizmo2dVertex { b, {}, color });
}

void Gizmos2d::rect(glm::vec2 center, glm::vec2 size, glm::vec4 color) {
  const glm::vec2 half = size * 0.5f;
  const glm::vec2 a = center - half;
  const glm::vec2 b = center + half;
  this->line({ a.x, a.y }, { b.x, a.y }, color);
  this->line({ b.x, a.y }, b, color);
  this->line(b, { a.x, b.y }, color);
  this->line({ a.x, b.y }, a, color);
}

void Gizmos2d::circle(glm::vec2 center, float radius, glm::vec4 color, uint32_t segments) {
  segments = std::max(segments, 3u);
  glm::vec2 previous = center + glm::vec2(radius, 0.f);
  for (uint32_t i = 1; i <= segments; ++i) {
    const float angle = float(i) / float(segments) * 6.28318530718f;
    const glm::vec2 current = center + glm::vec2(std::cos(angle), std::sin(angle)) * radius;
    this->line(previous, current, color);
    previous = current;
  }
}

void Gizmos2d::grid(glm::vec2 origin, glm::ivec2 cells, float cell_size, glm::vec4 color) {
  const int x_count = std::max(cells.x, 0);
  const int y_count = std::max(cells.y, 0);
  const float width = float(x_count) * cell_size;
  const float height = float(y_count) * cell_size;
  for (int x = 0; x <= x_count; ++x) {
    const float px = origin.x + float(x) * cell_size;
    this->line({ px, origin.y }, { px, origin.y + height }, color);
  }
  for (int y = 0; y <= y_count; ++y) {
    const float py = origin.y + float(y) * cell_size;
    this->line({ origin.x, py }, { origin.x + width, py }, color);
  }
}

Gizmos2dPlugin::Gizmos2dPlugin(Gizmos2dConfig config) : config_(std::move(config)) {}

std::string_view Gizmos2dPlugin::name() const {
  return "gizmos_2d";
}

std::vector<PluginId> Gizmos2dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<Sprite2dPlugin>() };
}

std::vector<PluginId> Gizmos2dPlugin::after_plugins() const {
  return { plugin_id<Sprite2dPlugin>() };
}

hierro::Status Gizmos2dPlugin::build(App& app) {
  app.world().ensure_resource<Gizmos2d>();
  app.add_system(Stage::First, [](World& world) {
    world.ensure_resource<Gizmos2d>().vertices.clear();
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<Scene2dTargets>();
    ImageId target = this->config_.target;
    if (targets.hdr_color != ImageId{}) {
      target = targets.hdr_color;
    }
    auto& pass = graph.add_pass("gizmos_2d");
    targets.hdr_writers.push_back(pass.id());
    pass.write_color(ColorAttachment { target, LoadOp::eLoad, {} });
    if (auto* sprite_pass = graph.pass(targets.sprite_pass); sprite_pass) {
      pass.after(*sprite_pass);
    }
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .topology = PrimitiveTopology::eLineList,
        .depth_test = false,
        .depth_write = false,
        .blend = BlendMode::eAlpha,
      }
    ));
    auto* world_ptr = &world;
    pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      const auto* gizmos = world_ptr->try_resource<Gizmos2d>();
      if (!gizmos || gizmos->vertices.empty()) {
        return hierro::Ok();
      }
      Camera2d camera;
      GlobalTransform camera_transform;
      bool found = false;
      auto view = world_ptr->registry().view<const Camera2d, const GlobalTransform>();
      for (const auto entity : view) {
        const auto& candidate = view.get<Camera2d>(entity);
        if (candidate.active) {
          camera = candidate;
          camera_transform = view.get<GlobalTransform>(entity);
          found = true;
          break;
        }
      }
      if (!found) {
        return hierro::Ok();
      }
      const auto extent = ctx.extent();
      Gizmo2dFrameUbo frame;
      frame.view_proj = view_proj_2d(camera, camera_transform, extent);
      HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
      HIERRO_ASSIGN_OR_RETURN(
        auto vertices_address,
        ctx.upload_transient(
          gizmos->vertices.data(),
          gizmos->vertices.size() * sizeof(Gizmo2dVertex),
          16
        )
      );
      ctx.push_data(Gizmo2dPush { vertices_address, frame_address });
      ctx.draw(static_cast<uint32_t>(gizmos->vertices.size()));
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
