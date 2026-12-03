#include "hierro/renderer/render_plugin.hpp"
#include "hierro/core/app.hpp"
#include <utility>

namespace hierro {

RenderPlugin::RenderPlugin(CanvasSpec spec) : spec_(std::move(spec)) {}

std::string_view RenderPlugin::name() const {
  return "render";
}

hierro::Status RenderPlugin::build(App& app) {
  ASSIGN_OR_RETURN(auto canvas, Canvas::create(this->spec_));
  const auto initial_extent = canvas->extent();
  ASSIGN_OR_RETURN(auto renderer, Renderer::init(*canvas));

  RenderDevice device { std::move(canvas), std::move(renderer), initial_extent };
  app.insert_resource<RenderDevice>(std::move(device));
  app.add_event<WindowResized>();

  app.add_system(Stage::First, [](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    if (!render->canvas->poll()) {
      if (auto* events = world.try_resource<Events<AppExit>>()) {
        events->send(AppExit { 0 });
      }
      return hierro::Ok();
    }
    const auto extent = render->canvas->extent();
    if (extent.width != render->last_extent.width || extent.height != render->last_extent.height) {
      render->last_extent = extent;
      if (auto* events = world.try_resource<Events<WindowResized>>()) {
        events->send(WindowResized { extent.width, extent.height });
      }
    }
    return hierro::Ok();
  });

  app.add_system(Stage::Render, [](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    if (auto* exits = world.try_resource<Events<AppExit>>(); exits && !exits->empty()) {
      return hierro::Ok();
    }
    return render->renderer->render_frame();
  });
  return hierro::Ok();
}

} // namespace hierro
