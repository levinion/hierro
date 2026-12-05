#include "hierro/window/window_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include <utility>

namespace hierro {

WindowPlugin::WindowPlugin(WindowConfig config) : config_(std::move(config)) {}

std::string_view WindowPlugin::name() const {
  return "window";
}

std::optional<std::string_view> WindowPlugin::slot() const {
  return "window_provider";
}

hierro::Status WindowPlugin::build(App& app) {
  ASSIGN_OR_RETURN(auto window, Window::create(this->config_));
  this->last_extent_ = window.extent();
  auto provider = window.surface_provider();
  app.insert_resource<Window>(std::move(window));
  app.insert_resource<std::shared_ptr<SurfaceProvider>>(std::move(provider));
  app.add_event<WindowResized>();

  app.add_system(Stage::First, [this](World& world) -> hierro::Status {
    auto* window = world.try_resource<Window>();
    if (!window) {
      return hierro::Ok();
    }
    if (!window->poll()) {
      if (auto* exits = world.try_resource<Events<AppExit>>()) {
        exits->send(AppExit { 0 });
      }
      return hierro::Ok();
    }
    const auto extent = window->extent();
    if (extent != this->last_extent_) {
      this->last_extent_ = extent;
      if (auto* events = world.try_resource<Events<WindowResized>>()) {
        events->send(WindowResized { extent.width, extent.height });
      }
    }

    InputBatch batch;
    window->drain_input(batch);
    if (auto* events = world.try_resource<Events<KeyEvent>>()) {
      for (auto& event : batch.keys) {
        events->send(std::move(event));
      }
    }
    if (auto* events = world.try_resource<Events<MouseButtonEvent>>()) {
      for (auto& event : batch.mouse_buttons) {
        events->send(std::move(event));
      }
    }
    if (auto* events = world.try_resource<Events<MouseMotionEvent>>()) {
      for (auto& event : batch.mouse_motions) {
        events->send(std::move(event));
      }
    }
    if (auto* events = world.try_resource<Events<MouseScrollEvent>>()) {
      for (auto& event : batch.mouse_scrolls) {
        events->send(std::move(event));
      }
    }
    if (auto* events = world.try_resource<Events<TextInputEvent>>()) {
      for (const auto& event : batch.text_inputs) {
        events->send(event);
      }
    }
    return hierro::Ok();
  });
  app.add_system(Stage::PostUpdate, [](World& world) {
    auto* window = world.try_resource<Window>();
    auto* options = world.try_resource<CursorOptions>();
    if (window && options) {
      window->set_cursor_locked(options->locked);
    }
  });
  return hierro::Ok();
}

} // namespace hierro
