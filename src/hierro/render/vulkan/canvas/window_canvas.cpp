#include "hierro/render/vulkan/canvas/window_canvas.hpp"
#include "hierro/core/status.hpp"
#include <GLFW/glfw3.h>
#include <mutex>
#include <spdlog/spdlog.h>
#include <string>

namespace hierro {
namespace {
  std::mutex g_glfw_mutex;
  int g_glfw_refcount = 0;

  bool acquire_glfw() {
    std::lock_guard lock(g_glfw_mutex);
    if (g_glfw_refcount == 0) {
      if (!glfwInit()) {
        return false;
      }
      glfwSetErrorCallback([](int code, const char* desc) {
        spdlog::error("GLFW error {}: {}", code, desc ? desc : "<null>");
      });
    }
    ++g_glfw_refcount;
    return true;
  }

  void release_glfw() {
    std::lock_guard lock(g_glfw_mutex);
    if (g_glfw_refcount == 0) {
      return;
    }
    --g_glfw_refcount;
    if (g_glfw_refcount == 0) {
      glfwTerminate();
    }
  }
} // namespace

WindowCanvasImpl::WindowCanvasImpl() = default;

WindowCanvasImpl::~WindowCanvasImpl() {
  if (this->window_) {
    glfwDestroyWindow(this->window_);
    this->window_ = nullptr;
  }
  if (this->glfw_acquired_) {
    this->glfw_acquired_ = false;
    release_glfw();
  }
}

hierro::StatusOr<std::unique_ptr<WindowCanvasImpl>>
WindowCanvasImpl::create(uint32_t width, uint32_t height, const std::string& title) {
  if (width == 0 || height == 0) {
    return hierro::InvalidArgument("WindowCanvas::create: extent must be non-zero");
  }
  if (title.empty()) {
    return hierro::InvalidArgument("WindowCanvas::create: title must be non-empty");
  }
  auto canvas = std::unique_ptr<WindowCanvasImpl>(new WindowCanvasImpl());

  if (!acquire_glfw()) {
    return hierro::Unsupported("WindowCanvasImpl: glfwInit failed (no display?)");
  }
  canvas->glfw_acquired_ = true;

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  canvas->window_ = glfwCreateWindow(int(width), int(height), title.c_str(), nullptr, nullptr);
  if (!canvas->window_) {
    const char* desc = nullptr;
    int code = glfwGetError(&desc);
    return hierro::Unsupported(
      std::string("WindowCanvasImpl: glfwCreateWindow failed: ") + (desc ? desc : "unknown")
      + " code " + std::to_string(code)
    );
  }
  canvas->last_extent_ = canvas->query_extent();
  return canvas;
}

vk::Extent2D WindowCanvasImpl::query_extent() const {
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

hierro::Extent2D WindowCanvasImpl::extent() const {
  auto ext = this->query_extent();
  if (ext.width == 0 || ext.height == 0) {
    return { 800, 600 };
  }
  return { ext.width, ext.height };
}

vk::Format WindowCanvasImpl::preferred_format() const {
  return vk::Format::eB8G8R8A8Srgb;
}

hierro::StatusOr<std::vector<const char*>> WindowCanvasImpl::instance_extensions() const {
  uint32_t count = 0;
  auto exts = glfwGetRequiredInstanceExtensions(&count);
  if (!exts) {
    return hierro::Unsupported(
      "WindowCanvasImpl: glfwGetRequiredInstanceExtensions failed (no display?)"
    );
  }
  return std::vector<const char*>(exts, exts + count);
}

hierro::StatusOr<vk::raii::SurfaceKHR>
WindowCanvasImpl::create_surface(vk::raii::Instance& instance) const {
  if (!this->window_) {
    return hierro::NotInitialized("WindowCanvasImpl: window is null");
  }
  VkSurfaceKHR surface = nullptr;
  if (glfwCreateWindowSurface(*instance, this->window_, nullptr, &surface) != VK_SUCCESS) {
    return hierro::DeviceError("WindowCanvasImpl: failed to create surface");
  }
  return vk::raii::SurfaceKHR(instance, surface);
}

bool WindowCanvasImpl::poll() {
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

bool WindowCanvasImpl::consume_resized() {
  bool r = this->resized_;
  this->resized_ = false;
  return r;
}

bool WindowCanvasImpl::is_minimized() const {
  if (!this->window_) {
    return true;
  }
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(this->window_, &width, &height);
  return width <= 0 || height <= 0;
}

} // namespace hierro
