#pragma once

#include "hierro/core/input.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/core/types.hpp"
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace hierro {

struct WindowConfig {
  uint32_t width = 1280;
  uint32_t height = 720;
  std::string title = "Hierro";
};

struct WindowResized {
  uint32_t width = 0;
  uint32_t height = 0;
};

class WindowImpl;

class Window {
public:
  static hierro::StatusOr<Window> create(const WindowConfig& config = {});

  Extent2D extent() const;
  glm::vec2 content_scale() const;
  bool is_minimized() const;
  bool poll();
  bool consume_resized();
  void drain_input(InputBatch& out);
  bool poll_gamepad(uint32_t index, GamepadState& out) const;
  std::string clipboard_text() const;
  void set_clipboard_text(std::string_view text);
  void set_cursor_locked(bool locked);
  // Opaque surface bridge for RenderPlugin; keeps the window alive through the
  // shared provider even if the Window resource is destroyed first.
  std::shared_ptr<SurfaceProvider> surface_provider() const;

private:
  explicit Window(std::shared_ptr<WindowImpl> impl);
  std::shared_ptr<WindowImpl> impl_;
};

} // namespace hierro
