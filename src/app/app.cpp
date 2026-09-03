#include "hierro/app/app.hpp"
#include "hierro/status.hpp" // IWYU pragma: keep

namespace hierro {

absl::StatusOr<std::unique_ptr<Application>> Application::init() {
  auto app = std::make_unique<Application>();
  ASSIGN_OR_RETURN(app->window, Window::init(app.get()));
  ASSIGN_OR_RETURN(app->renderer, Renderer::init(app->window.get()));
  return app;
}

absl::Status Application::run() {
  while (this->window->poll()) {
    RETURN_IF_ERROR(this->renderer->draw_frame());
  }
  return absl::OkStatus();
}

} // namespace hierro
