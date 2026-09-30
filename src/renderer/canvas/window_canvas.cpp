#include "hierro/renderer/canvas/window_canvas.hpp"
#include "hierro/status.hpp"
#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>
#include <string>

namespace hierro {

WindowCanvas::WindowCanvas() = default;

WindowCanvas::~WindowCanvas() {
  if (this->window_) {
    glfwDestroyWindow(this->window_);
  }
  glfwTerminate();
}

hierro::StatusOr<std::unique_ptr<WindowCanvas>>
WindowCanvas::create(uint32_t width, uint32_t height, const std::string& title) {
  if (width == 0 || height == 0) {
    return hierro::InvalidArgument("WindowCanvas::create: extent must be non-zero");
  }
  if (title.empty()) {
    return hierro::InvalidArgument("WindowCanvas::create: title must be non-empty");
  }
  auto canvas = std::unique_ptr<WindowCanvas>(new WindowCanvas());

  if (!glfwInit()) {
    return hierro::Unsupported("WindowCanvas: glfwInit failed (no display?)");
  }
  glfwSetErrorCallback([](int code, const char* desc) {
    spdlog::error("GLFW error {}: {}", code, desc ? desc : "<null>");
  });

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  canvas->window_ = glfwCreateWindow(int(width), int(height), title.c_str(), nullptr, nullptr);
  if (!canvas->window_) {
    const char* desc = nullptr;
    int code = glfwGetError(&desc);
    glfwTerminate();
    return hierro::Unsupported(
      std::string("WindowCanvas: glfwCreateWindow failed: ") + (desc ? desc : "unknown") + " code "
      + std::to_string(code)
    );
  }
  canvas->last_extent_ = canvas->query_extent();
  return canvas;
}

vk::Extent2D WindowCanvas::query_extent() const {
  int width = 0, height = 0;
  if (!this->window_) {
    return { 800, 600 };
  }
  glfwGetFramebufferSize(this->window_, &width, &height);
  if (width <= 0 || height <= 0) {
    // Minimized: keep the last size; blocking here would starve poll().
    if (this->last_extent_.width == 0 || this->last_extent_.height == 0) {
      return { 800, 600 };
    }
    return this->last_extent_;
  }
  return { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
}

hierro::Extent2D WindowCanvas::extent() const {
  auto ext = this->query_extent();
  if (ext.width == 0 || ext.height == 0) {
    return { 800, 600 };
  }
  return { ext.width, ext.height };
}

vk::Format WindowCanvas::preferred_format() const {
  return vk::Format::eB8G8R8A8Srgb;
}

hierro::StatusOr<std::vector<const char*>> WindowCanvas::instance_extensions() const {
  uint32_t count = 0;
  auto exts = glfwGetRequiredInstanceExtensions(&count);
  if (!exts) {
    return hierro::Unsupported(
      "WindowCanvas: glfwGetRequiredInstanceExtensions failed (no display?)"
    );
  }
  return std::vector<const char*>(exts, exts + count);
}

hierro::StatusOr<vk::raii::SurfaceKHR> WindowCanvas::create_surface(vk::raii::Instance& instance) {
  if (!this->window_) {
    return hierro::NotInitialized("WindowCanvas: window is null");
  }
  VkSurfaceKHR surface = nullptr;
  if (glfwCreateWindowSurface(*instance, this->window_, nullptr, &surface) != VK_SUCCESS) {
    return hierro::DeviceError("WindowCanvas: failed to create surface");
  }
  return vk::raii::SurfaceKHR(instance, surface);
}

bool WindowCanvas::poll() {
  if (!this->window_ || glfwWindowShouldClose(this->window_)) {
    return false;
  }
  glfwPollEvents();
  vk::Extent2D now = this->query_extent();
  if (now.width != this->last_extent_.width || now.height != this->last_extent_.height) {
    this->last_extent_ = now;
    this->resized_ = true;
  }
  return true;
}

bool WindowCanvas::consume_resized() {
  bool r = this->resized_;
  this->resized_ = false;
  return r;
}

bool WindowCanvas::is_minimized() const {
  if (!this->window_) {
    return true;
  }
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(this->window_, &width, &height);
  return width <= 0 || height <= 0;
}

} // namespace hierro
