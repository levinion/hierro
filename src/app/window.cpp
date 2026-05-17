#include "hierro/app/window.hpp"
#include "hierro/app/app.hpp"
#include <GLFW/glfw3.h>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {
std::unique_ptr<Window> Window::init(Application* app) {
  auto window = std::make_unique<Window>();
  window->app = app;

  glfwInit();

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  constexpr uint32_t WIDTH = 800;
  constexpr uint32_t HEIGHT = 600;

  window->window = glfwCreateWindow(WIDTH, HEIGHT, "Hierro", nullptr, nullptr);
  glfwSetWindowUserPointer(window->window, app);
  glfwSetFramebufferSizeCallback(
    window->window,
    [](GLFWwindow* window, int width, int height) {
      auto app =
        reinterpret_cast<Application*>(glfwGetWindowUserPointer(window));
      app->renderer->framebuffer_resized = true;
    }
  );

  return window;
}

bool Window::poll() {
  if (glfwWindowShouldClose(this->window)) {
    return false;
  }
  glfwPollEvents();
  return true;
}

void Window::destroy() {
  glfwDestroyWindow(this->window);
  glfwTerminate();
}

std::pair<int, int> Window::get_frame_buffer_size() {
  int width = 0, height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  while (width == 0 || height == 0) {
    glfwGetFramebufferSize(window, &width, &height);
    glfwWaitEvents();
  }
  return { width, height };
}

absl::StatusOr<vk::raii::SurfaceKHR>
Window::create_surface(vk::raii::Instance& instance) {
  VkSurfaceKHR _surface;
  if (
    glfwCreateWindowSurface(*instance, this->window, nullptr, &_surface) != 0
  ) {
    return absl::InternalError("failed to create window surface!");
  }
  return vk::raii::SurfaceKHR(instance, _surface);
}

std::vector<const char*> Window::get_extensions() {
  uint32_t glfw_extension_count = 0;
  auto glfw_extensions =
    glfwGetRequiredInstanceExtensions(&glfw_extension_count);

  std::vector extensions(
    glfw_extensions,
    glfw_extensions + glfw_extension_count
  );

  return extensions;
}
} // namespace hierro
