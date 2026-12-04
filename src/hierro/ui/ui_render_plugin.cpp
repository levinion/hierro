#include "hierro/ui/ui_render_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/ui/ui_draw_list.hpp"
#include <cstddef>
#include <glm/glm.hpp>
#include <utility>

namespace hierro {
namespace {
  struct alignas(8) UiPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    glm::vec2 screen_size { 1.f };
    uint32_t texture = UINT32_MAX;
    uint32_t sampler = UINT32_MAX;
    uint32_t flags = 0;
    int32_t vertex_offset = 0;
  };

  static_assert(sizeof(UiPush) == 40);
} // namespace

UiRenderPlugin::UiRenderPlugin(UiRenderConfig config) : config_(std::move(config)) {}

std::string_view UiRenderPlugin::name() const {
  return "ui_render";
}

std::optional<std::string_view> UiRenderPlugin::slot() const {
  return "ui_renderer";
}

std::vector<PluginId> UiRenderPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>() };
}

std::vector<std::string_view> UiRenderPlugin::after_slots() const {
  return { "main_renderer", "skybox", "anti_aliasing", "post_process" };
}

hierro::Status UiRenderPlugin::build(App& app) {
  app.world().ensure_resource<UiDrawQueue>();
  app.world().ensure_resource<UiInputCapture>();
  app.add_system(Stage::First, [](World& world) {
    world.resource<UiDrawQueue>().clear();
    world.resource<UiInputCapture>() = {};
  });
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto* world_ptr = &world;
    auto& pass = graph.add_pass("ui_overlay");
    pass.write_color(ColorAttachment { this->config_.target, LoadOp::eLoad, {} });
    RETURN_IF_ERROR(pass.attach_pipeline(
      this->config_.shader_path,
      GraphicsPipelineState {
        .cull_mode = CullMode::eNone,
        .depth_test = false,
        .depth_write = false,
        .blend = BlendMode::eAlpha,
        .samples = graph.image_samples(this->config_.target),
      }
    ));
    pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
      auto& queue = world_ptr->resource<UiDrawQueue>();
      queue.sort();
      const auto extent = ctx.extent();
      for (auto& batch : queue.batches) {
        auto& list = batch.list;
        if (list.vertices.empty() || list.indices.empty()) {
          continue;
        }
        ASSIGN_OR_RETURN(
          auto vertex_address,
          ctx.upload_transient(
            list.vertices.data(),
            list.vertices.size() * sizeof(UiVertex),
            alignof(UiVertex)
          )
        );
        ASSIGN_OR_RETURN(
          auto index_address,
          ctx.upload_transient(
            list.indices.data(),
            list.indices.size() * sizeof(uint32_t),
            alignof(uint32_t)
          )
        );
        for (const auto& command : list.commands) {
          if (command.index_count == 0) {
            continue;
          }
          ctx.set_scissor(
            command.scissor.x,
            command.scissor.y,
            command.scissor.width,
            command.scissor.height
          );
          ctx.push_data(
            UiPush {
              vertex_address,
              index_address,
              glm::vec2(float(extent.width), float(extent.height)),
              command.texture.image,
              command.texture.sampler,
              command.flags,
              command.vertex_offset,
            }
          );
          ctx.draw(command.index_count, 1, command.index_offset, 0);
        }
      }
      return hierro::Ok();
    });
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
