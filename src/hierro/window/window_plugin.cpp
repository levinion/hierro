#include "hierro/window/window_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include <array>
#include <utility>

namespace hierro {

namespace {
  std::string read_window_clipboard(World* world) {
    auto* window = world->try_resource<Window>();
    return window ? window->clipboard_text() : std::string {};
  }

  void write_window_clipboard(World* world, std::string_view text) {
    if (auto* window = world->try_resource<Window>(); window) {
      window->set_clipboard_text(text);
    }
  }

  void install_window_clipboard(World& world) {
    auto* world_ptr = &world;
    auto& clipboard = world.ensure_resource<Clipboard>();
    clipboard.get_text = [world_ptr] { return read_window_clipboard(world_ptr); };
    clipboard.set_text = [world_ptr](std::string_view text) {
      write_window_clipboard(world_ptr, text);
    };
  }

  hierro::Status sync_window_events(World& world, Extent2D& last_extent) {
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
    if (extent != last_extent) {
      last_extent = extent;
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
    if (auto* events = world.try_resource<Events<FileDropEvent>>()) {
      for (auto& event : batch.file_drops) {
        events->send(std::move(event));
      }
    }
    return hierro::Ok();
  }

  void poll_window_gamepads(World& world) {
    auto* window = world.try_resource<Window>();
    auto* input = world.try_resource<Input>();
    if (!window || !input) {
      return;
    }
    for (uint32_t i = 0; i < kMaxGamepads; ++i) {
      GamepadState next;
      if (!window->poll_gamepad(i, next)) {
        input->gamepad(i) = {};
        continue;
      }
      auto& current = input->gamepad(i);
      for (size_t button = 0; button < next.buttons.size(); ++button) {
        next.just_pressed[button] = next.buttons[button] && !current.buttons[button];
      }
      current = std::move(next);
    }
  }

  void apply_window_cursor_lock(World& world) {
    auto* window = world.try_resource<Window>();
    auto* options = world.try_resource<CursorOptions>();
    if (window && options) {
      window->set_cursor_locked(options->locked);
    }
  }
} // namespace

WindowPlugin::WindowPlugin(WindowConfig config) : config_(std::move(config)) {}

std::string_view WindowPlugin::name() const {
  return "window";
}

hierro::Status WindowPlugin::build(App& app) {
  HIERRO_ASSIGN_OR_RETURN(auto window, Window::create(this->config_));
  this->last_extent_ = window.extent();
  auto provider = window.surface_provider();
  app.insert_resource<Window>(std::move(window));
  app.insert_resource<std::shared_ptr<SurfaceProvider>>(std::move(provider));
  install_window_clipboard(app.world());
  app.add_event<WindowResized>();
  app.world().ensure_resource<Events<FileDropEvent>>();
  app.add_system(Stage::First, [this](World& world) -> hierro::Status {
    return sync_window_events(world, this->last_extent_);
  });
  app.add_system(Stage::Update, poll_window_gamepads);
  app.add_system(Stage::PostUpdate, apply_window_cursor_lock);
  return hierro::Ok();
}

} // namespace hierro
