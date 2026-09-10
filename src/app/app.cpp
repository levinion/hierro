#include "hierro/app/app.hpp"
#include "hierro/status.hpp"

namespace hierro {

hierro::StatusOr<std::unique_ptr<Application>> Application::init(std::unique_ptr<Canvas> canvas) {
  if (!canvas) {
    return hierro::InvalidArgument(
      "Application::init: canvas is null (build one via Canvas::create)"
    );
  }
  auto app = std::unique_ptr<Application>(new Application());
  app->canvas_ = std::move(canvas);
  ASSIGN_OR_RETURN(app->renderer_, Renderer::init(*app->canvas_));
  return app;
}

hierro::Status Application::render_frame() {
  return this->renderer_->render_frame();
}

bool Application::poll() {
  return this->canvas_->poll();
}

Renderer& Application::renderer() {
  return *this->renderer_;
}

RenderGraph& Application::graph() {
  return this->renderer_->graph();
}

} // namespace hierro
