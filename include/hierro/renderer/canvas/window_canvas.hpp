#pragma once

#include "hierro/renderer/canvas/canvas.hpp"

// Defined in <GLFW/glfw3.h>; kept out of this header.
struct GLFWwindow;

namespace hierro {

class WindowCanvas final: public Canvas {
public:
  static hierro::StatusOr<std::unique_ptr<WindowCanvas>>
  create(uint32_t width = 800, uint32_t height = 600, const std::string& title = "Hierro");
  ~WindowCanvas() override;

  WindowCanvas(const WindowCanvas&) = delete;
  WindowCanvas& operator=(const WindowCanvas&) = delete;

  hierro::Extent2D extent() const override;
  vk::Format preferred_format() const override;
  hierro::StatusOr<std::vector<const char*>> instance_extensions() const override;
  hierro::StatusOr<vk::raii::SurfaceKHR> create_surface(vk::raii::Instance& instance) override;
  bool poll() override;
  bool consume_resized() override;
  bool is_minimized() const override;

private:
  WindowCanvas();

  // Never blocks: returns the last known extent while minimized.
  vk::Extent2D query_extent() const;

  ::GLFWwindow* window_ = nullptr;
  vk::Extent2D last_extent_ { 0, 0 };
  bool resized_ = false;
  bool glfw_acquired_ = false;
};

} // namespace hierro
