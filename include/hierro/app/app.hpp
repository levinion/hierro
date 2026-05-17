#pragma once

#include "hierro/renderer/renderer.hpp"
#include "hierro/app/window.hpp"
#include <GLFW/glfw3.h>
#include <memory>

namespace hierro {
class Application {
public:
  std::unique_ptr<Window> window;

  absl::Status run();

  std::unique_ptr<Renderer> renderer;

  static absl::StatusOr<std::unique_ptr<Application>> init();
};
} // namespace hierro
