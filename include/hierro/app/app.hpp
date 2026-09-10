#pragma once

#include "hierro/renderer/canvas/canvas.hpp"
#include "hierro/renderer/renderer.hpp"
#include <memory>

namespace hierro {
class Application {
public:
  // Takes an independently built canvas (see Canvas::create).
  static hierro::StatusOr<std::unique_ptr<Application>> init(std::unique_ptr<Canvas> canvas);

  // Renders one frame, windowed or headless.
  hierro::Status render_frame();

  // False means quit (window close); headless never goes false.
  bool poll();

  // Borrowed; valid for the application's lifetime.
  Renderer& renderer();
  RenderGraph& graph();

private:
  Application() = default;

  // Never null after init().
  std::unique_ptr<Canvas> canvas_;
  std::unique_ptr<Renderer> renderer_;
};
} // namespace hierro
