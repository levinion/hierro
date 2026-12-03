#pragma once

#include "hierro/render/vulkan/canvas/canvas_internal.hpp"
#include <vulkan/vulkan.hpp>

struct GLFWwindow;

namespace hierro {

class WindowCanvasImpl final: public CanvasImpl {
public:
  static hierro::StatusOr<std::unique_ptr<WindowCanvasImpl>>
  create(uint32_t width = 800, uint32_t height = 600, const std::string& title = "Hierro");
  ~WindowCanvasImpl() override;

  WindowCanvasImpl(const WindowCanvasImpl&) = delete;
  WindowCanvasImpl& operator=(const WindowCanvasImpl&) = delete;

  hierro::Extent2D extent() const override;
  vk::Format preferred_format() const override;
  hierro::StatusOr<std::vector<const char*>> instance_extensions() const override;
  hierro::StatusOr<vk::raii::SurfaceKHR>
  create_surface(vk::raii::Instance& instance) const override;
  bool poll() override;
  bool consume_resized() override;
  bool is_minimized() const override;
  void drain_input(InputBatch& out) override;
  void set_cursor_locked(bool locked) override;
  glm::vec2 content_scale() const override;

private:
  WindowCanvasImpl();

  // Never blocks: returns the last known extent while minimized.
  vk::Extent2D query_extent() const;

  static void key_callback(::GLFWwindow* window, int key, int scancode, int action, int mods);
  static void mouse_button_callback(::GLFWwindow* window, int button, int action, int mods);
  static void cursor_position_callback(::GLFWwindow* window, double x, double y);
  static void scroll_callback(::GLFWwindow* window, double dx, double dy);

  ::GLFWwindow* window_ = nullptr;
  vk::Extent2D last_extent_ { 0, 0 };
  bool resized_ = false;
  bool glfw_acquired_ = false;
  InputBatch pending_input_;
  bool has_cursor_pos_ = false;
  double last_cursor_x_ = 0.0;
  double last_cursor_y_ = 0.0;
};

} // namespace hierro
