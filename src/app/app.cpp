#include "hierro/app/app.hpp"
#include "hierro/status.hpp" // IWYU pragma: keep
#include <spdlog/spdlog.h>

namespace hierro {

absl::StatusOr<std::unique_ptr<Application>> Application::init() {
  spdlog::set_error_handler([](const std::string& msg) {});

  auto app = std::make_unique<Application>();
  app->window = Window::init(app.get());
  ASSIGN_OR_RETURN(app->renderer, Renderer::init(app->window.get()));
  return app;
}

absl::Status Application::run() {
  while (this->window->poll()) {
    RETURN_IF_ERROR(renderer->draw_frame());
  }
  return absl::OkStatus();
}

} // namespace hierro
