#include "hierro/app/window.hpp"
#include "hierro/app/app.hpp"
#include "hierro/status.hpp"
#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {
absl::StatusOr<std::unique_ptr<Window>> Window::init(Application* app) {
  auto window = std::make_unique<Window>();

  if (!glfwInit()) {
    return absl::InternalError("glfwInit failed (no display?)");
  }
  glfwSetErrorCallback([](int code, const char* desc) {
    spdlog::error("GLFW error {}: {}", code, desc ? desc : "<null>");
  });

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);

  constexpr uint32_t WIDTH = 800;
  constexpr uint32_t HEIGHT = 600;

  window->window = glfwCreateWindow(WIDTH, HEIGHT, "Hierro", nullptr, nullptr);
  if (!window->window) {
    const char* desc = nullptr;
    int code = glfwGetError(&desc);
    glfwTerminate();
    return absl::InternalError(std::string("glfwCreateWindow failed: ") + (desc ? desc : "unknown") + " code " + std::to_string(code));
  }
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
  if (!this->window) {
    return false;
  }
  if (glfwWindowShouldClose(this->window)) {
    return false;
  }
  glfwPollEvents();
  return true;
}

Window::~Window() {
  if (this->window) {
    glfwDestroyWindow(this->window);
  }
  glfwTerminate();
}

std::pair<int, int> Window::get_frame_buffer_size() {
  int width = 0, height = 0;
  if (!this->window) {
    return { 800, 600 };
  }
  glfwGetFramebufferSize(this->window, &width, &height);
  while (width == 0 || height == 0) {
    glfwGetFramebufferSize(this->window, &width, &height);
    glfwWaitEvents();
  }
  return { width, height };
}

absl::StatusOr<vk::raii::SurfaceKHR>
Window::create_surface(vk::raii::Instance& instance) {
  if (!this->window) {
    return absl::InternalError("window is null, cannot create surface");
  }
  VkSurfaceKHR _surface = nullptr;
  if (
    glfwCreateWindowSurface(*instance, this->window, nullptr, &_surface)
    != VK_SUCCESS
  ) {
    return absl::InternalError("failed to create window surface!");
  }
  return vk::raii::SurfaceKHR(instance, _surface);
}

absl::StatusOr<std::vector<const char*>> Window::get_extensions() {
  uint32_t glfw_extension_count = 0;
  auto glfw_extensions =
    glfwGetRequiredInstanceExtensions(&glfw_extension_count);
  if (!glfw_extensions) {
    return absl::InternalError(
      "glfwGetRequiredInstanceExtensions failed (no display?)"
    );
  }
  std::vector extensions(
    glfw_extensions,
    glfw_extensions + glfw_extension_count
  );
  return extensions;
}
} // namespace hierro
