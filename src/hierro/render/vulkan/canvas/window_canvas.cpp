#include "hierro/render/vulkan/canvas/window_canvas.hpp"
#include "hierro/core/status.hpp"
#include <GLFW/glfw3.h>
#include <iterator>
#include <utility>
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

  Key map_key(int key) {
    if (key >= GLFW_KEY_A && key <= GLFW_KEY_Z) {
      return static_cast<Key>(static_cast<uint16_t>(Key::A) + uint16_t(key - GLFW_KEY_A));
    }
    if (key >= GLFW_KEY_0 && key <= GLFW_KEY_9) {
      return static_cast<Key>(static_cast<uint16_t>(Key::Num0) + uint16_t(key - GLFW_KEY_0));
    }
    if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F12) {
      return static_cast<Key>(static_cast<uint16_t>(Key::F1) + uint16_t(key - GLFW_KEY_F1));
    }
    switch (key) {
      case GLFW_KEY_SPACE:
        return Key::Space;
      case GLFW_KEY_ESCAPE:
        return Key::Escape;
      case GLFW_KEY_ENTER:
      case GLFW_KEY_KP_ENTER:
        return Key::Enter;
      case GLFW_KEY_TAB:
        return Key::Tab;
      case GLFW_KEY_LEFT_SHIFT:
        return Key::LeftShift;
      case GLFW_KEY_RIGHT_SHIFT:
        return Key::RightShift;
      case GLFW_KEY_LEFT_CONTROL:
        return Key::LeftControl;
      case GLFW_KEY_RIGHT_CONTROL:
        return Key::RightControl;
      case GLFW_KEY_LEFT_ALT:
        return Key::LeftAlt;
      case GLFW_KEY_RIGHT_ALT:
        return Key::RightAlt;
      case GLFW_KEY_UP:
        return Key::Up;
      case GLFW_KEY_DOWN:
        return Key::Down;
      case GLFW_KEY_LEFT:
        return Key::Left;
      case GLFW_KEY_RIGHT:
        return Key::Right;
      default:
        return Key::Unknown;
    }
  }

  MouseButton map_mouse_button(int button) {
    switch (button) {
      case GLFW_MOUSE_BUTTON_LEFT:
        return MouseButton::Left;
      case GLFW_MOUSE_BUTTON_RIGHT:
        return MouseButton::Right;
      case GLFW_MOUSE_BUTTON_MIDDLE:
        return MouseButton::Middle;
      default:
        return MouseButton::Other;
    }
  }

  ButtonState map_button_state(int action) {
    return action == GLFW_RELEASE ? ButtonState::Released : ButtonState::Pressed;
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
  glfwSetWindowUserPointer(canvas->window_, canvas.get());
  glfwSetKeyCallback(canvas->window_, &WindowCanvasImpl::key_callback);
  glfwSetMouseButtonCallback(canvas->window_, &WindowCanvasImpl::mouse_button_callback);
  glfwSetCursorPosCallback(canvas->window_, &WindowCanvasImpl::cursor_position_callback);
  glfwSetScrollCallback(canvas->window_, &WindowCanvasImpl::scroll_callback);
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

void WindowCanvasImpl::drain_input(InputBatch& out) {
  out.keys.insert(
    out.keys.end(),
    std::make_move_iterator(this->pending_input_.keys.begin()),
    std::make_move_iterator(this->pending_input_.keys.end())
  );
  out.mouse_buttons.insert(
    out.mouse_buttons.end(),
    std::make_move_iterator(this->pending_input_.mouse_buttons.begin()),
    std::make_move_iterator(this->pending_input_.mouse_buttons.end())
  );
  out.mouse_motions.insert(
    out.mouse_motions.end(),
    std::make_move_iterator(this->pending_input_.mouse_motions.begin()),
    std::make_move_iterator(this->pending_input_.mouse_motions.end())
  );
  out.mouse_scrolls.insert(
    out.mouse_scrolls.end(),
    std::make_move_iterator(this->pending_input_.mouse_scrolls.begin()),
    std::make_move_iterator(this->pending_input_.mouse_scrolls.end())
  );
  this->pending_input_ = {};
}

glm::vec2 WindowCanvasImpl::content_scale() const {
  if (!this->window_) {
    return { 1.f, 1.f };
  }
  int framebuffer_width = 0;
  int framebuffer_height = 0;
  int window_width = 0;
  int window_height = 0;
  glfwGetFramebufferSize(this->window_, &framebuffer_width, &framebuffer_height);
  glfwGetWindowSize(this->window_, &window_width, &window_height);
  if (
    window_width <= 0 || window_height <= 0 || framebuffer_width <= 0 || framebuffer_height <= 0
  ) {
    return { 1.f, 1.f };
  }
  return {
    float(framebuffer_width) / float(window_width),
    float(framebuffer_height) / float(window_height),
  };
}

void WindowCanvasImpl::set_cursor_locked(bool locked) {
  this->has_cursor_pos_ = false;
  if (!this->window_) {
    return;
  }
  glfwSetInputMode(this->window_, GLFW_CURSOR, locked ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
}

void WindowCanvasImpl::key_callback(::GLFWwindow* window, int key, int, int action, int) {
  auto* self = static_cast<WindowCanvasImpl*>(glfwGetWindowUserPointer(window));
  if (!self || action == GLFW_RELEASE) {
    if (self) {
      self->pending_input_.keys.push_back(KeyEvent { map_key(key), ButtonState::Released, false });
    }
    return;
  }
  if (action == GLFW_PRESS || action == GLFW_REPEAT) {
    self->pending_input_.keys.push_back(
      KeyEvent { map_key(key), ButtonState::Pressed, action == GLFW_REPEAT }
    );
  }
}

void WindowCanvasImpl::mouse_button_callback(::GLFWwindow* window, int button, int action, int) {
  auto* self = static_cast<WindowCanvasImpl*>(glfwGetWindowUserPointer(window));
  if (!self || (action != GLFW_PRESS && action != GLFW_RELEASE)) {
    return;
  }
  self->pending_input_.mouse_buttons.push_back(
    MouseButtonEvent { map_mouse_button(button), map_button_state(action) }
  );
}

void WindowCanvasImpl::cursor_position_callback(::GLFWwindow* window, double x, double y) {
  auto* self = static_cast<WindowCanvasImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  float dx = 0.f;
  float dy = 0.f;
  if (!self->has_cursor_pos_) {
    self->has_cursor_pos_ = true;
  } else {
    dx = float(x - self->last_cursor_x_);
    dy = float(y - self->last_cursor_y_);
  }
  self->last_cursor_x_ = x;
  self->last_cursor_y_ = y;
  self->pending_input_.mouse_motions.push_back(MouseMotionEvent { dx, dy, float(x), float(y) });
}

void WindowCanvasImpl::scroll_callback(::GLFWwindow* window, double dx, double dy) {
  auto* self = static_cast<WindowCanvasImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  self->pending_input_.mouse_scrolls.push_back(MouseScrollEvent { float(dx), float(dy) });
}

} // namespace hierro
