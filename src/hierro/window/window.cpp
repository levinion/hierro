#include "hierro/window/window.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include <vulkan/vulkan.h>
#include <GLFW/glfw3.h>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>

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
        hierro::log::error("window", "GLFW error {}: {}", code, desc ? desc : "<null>");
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
      case GLFW_KEY_BACKSPACE:
        return Key::Backspace;
      case GLFW_KEY_DELETE:
        return Key::Delete;
      case GLFW_KEY_HOME:
        return Key::Home;
      case GLFW_KEY_END:
        return Key::End;
      case GLFW_KEY_PAGE_UP:
        return Key::PageUp;
      case GLFW_KEY_PAGE_DOWN:
        return Key::PageDown;
      case GLFW_KEY_INSERT:
        return Key::Insert;
      case GLFW_KEY_CAPS_LOCK:
        return Key::CapsLock;
      case GLFW_KEY_NUM_LOCK:
        return Key::NumLock;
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
      case GLFW_KEY_LEFT_SUPER:
        return Key::LeftSuper;
      case GLFW_KEY_RIGHT_SUPER:
        return Key::RightSuper;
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
      case GLFW_MOUSE_BUTTON_4:
        return MouseButton::Side;
      case GLFW_MOUSE_BUTTON_5:
        return MouseButton::Extra;
      default:
        return MouseButton::Other;
    }
  }

  ButtonState map_button_state(int action) {
    return action == GLFW_RELEASE ? ButtonState::Released : ButtonState::Pressed;
  }
} // namespace

class WindowImpl final: public SurfaceProvider {
public:
  static hierro::StatusOr<std::shared_ptr<WindowImpl>> create(const WindowConfig& config);

  ~WindowImpl() override;

  WindowImpl(const WindowImpl&) = delete;
  WindowImpl& operator=(const WindowImpl&) = delete;

  Extent2D extent() const override;
  bool consume_resized() override;
  bool is_minimized() const override;
  hierro::StatusOr<std::vector<const char*>> vulkan_instance_extensions() const override;
  hierro::Status create_vulkan_surface(void* vk_instance, uint64_t* out_surface) const override;
  std::string_view backend_name() const override;
  float content_scale() const override;

  bool poll();
  void drain_input(InputBatch& out);
  bool poll_gamepad(uint32_t index, GamepadState& out) const;
  std::string clipboard_text() const;
  void set_clipboard_text(std::string_view text);
  void set_cursor_locked(bool locked);
  glm::vec2 content_scale_vec() const;

private:
  WindowImpl() = default;

  Extent2D query_extent() const;

  static void key_callback(::GLFWwindow* window, int key, int scancode, int action, int mods);
  static void mouse_button_callback(::GLFWwindow* window, int button, int action, int mods);
  static void cursor_position_callback(::GLFWwindow* window, double x, double y);
  static void scroll_callback(::GLFWwindow* window, double dx, double dy);
  static void char_callback(::GLFWwindow* window, unsigned int codepoint);
  static void drop_callback(::GLFWwindow* window, int count, const char** paths);

  ::GLFWwindow* window_ = nullptr;
  Extent2D last_extent_ { 0, 0 };
  bool resized_ = false;
  bool glfw_acquired_ = false;
  InputBatch pending_input_;
  bool has_cursor_pos_ = false;
  bool cursor_locked_ = false;
  double last_cursor_x_ = 0.0;
  double last_cursor_y_ = 0.0;
};

WindowImpl::~WindowImpl() {
  if (this->window_) {
    glfwDestroyWindow(this->window_);
    this->window_ = nullptr;
  }
  if (this->glfw_acquired_) {
    this->glfw_acquired_ = false;
    release_glfw();
  }
}

hierro::StatusOr<std::shared_ptr<WindowImpl>> WindowImpl::create(const WindowConfig& config) {
  if (config.width == 0 || config.height == 0) {
    return hierro::InvalidArgument("Window::create: extent must be non-zero");
  }
  if (config.title.empty()) {
    return hierro::InvalidArgument("Window::create: title must be non-empty");
  }
  auto window = std::shared_ptr<WindowImpl>(new WindowImpl());
  if (!acquire_glfw()) {
    return hierro::Unsupported("WindowImpl: glfwInit failed (no display?)");
  }
  window->glfw_acquired_ = true;

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
  window->window_ =
    glfwCreateWindow(int(config.width), int(config.height), config.title.c_str(), nullptr, nullptr);
  if (!window->window_) {
    const char* desc = nullptr;
    int code = glfwGetError(&desc);
    return hierro::Unsupported(
      std::string("WindowImpl: glfwCreateWindow failed: ") + (desc ? desc : "unknown") + " code "
      + std::to_string(code)
    );
  }
  glfwSetWindowUserPointer(window->window_, window.get());
  glfwSetKeyCallback(window->window_, &WindowImpl::key_callback);
  glfwSetMouseButtonCallback(window->window_, &WindowImpl::mouse_button_callback);
  glfwSetCursorPosCallback(window->window_, &WindowImpl::cursor_position_callback);
  glfwSetScrollCallback(window->window_, &WindowImpl::scroll_callback);
  glfwSetCharCallback(window->window_, &WindowImpl::char_callback);
  glfwSetDropCallback(window->window_, &WindowImpl::drop_callback);
  window->last_extent_ = window->query_extent();
  return window;
}

Extent2D WindowImpl::query_extent() const {
  int width = 0;
  int height = 0;
  if (!this->window_) {
    return this->last_extent_.width > 0 ? this->last_extent_ : Extent2D { 1280, 720 };
  }
  glfwGetFramebufferSize(this->window_, &width, &height);
  if (width <= 0 || height <= 0) {
    if (this->last_extent_.width == 0 || this->last_extent_.height == 0) {
      return { 1280, 720 };
    }
    return this->last_extent_;
  }
  return { static_cast<uint32_t>(width), static_cast<uint32_t>(height) };
}

Extent2D WindowImpl::extent() const {
  const auto ext = this->query_extent();
  if (ext.width == 0 || ext.height == 0) {
    return { 1280, 720 };
  }
  return ext;
}

bool WindowImpl::poll() {
  if (!this->window_ || glfwWindowShouldClose(this->window_)) {
    return false;
  }
  glfwPollEvents();
  const auto now = this->query_extent();
  if (now.width != this->last_extent_.width || now.height != this->last_extent_.height) {
    this->last_extent_ = now;
    this->resized_ = true;
  }
  return true;
}

bool WindowImpl::consume_resized() {
  const bool resized = this->resized_;
  this->resized_ = false;
  return resized;
}

bool WindowImpl::is_minimized() const {
  if (!this->window_) {
    return true;
  }
  int width = 0;
  int height = 0;
  glfwGetFramebufferSize(this->window_, &width, &height);
  return width <= 0 || height <= 0;
}

hierro::StatusOr<std::vector<const char*>> WindowImpl::vulkan_instance_extensions() const {
  uint32_t count = 0;
  const auto* extensions = glfwGetRequiredInstanceExtensions(&count);
  if (!extensions) {
    return hierro::Unsupported(
      "WindowImpl: glfwGetRequiredInstanceExtensions failed (no display?)"
    );
  }
  return std::vector<const char*>(extensions, extensions + count);
}

hierro::Status WindowImpl::create_vulkan_surface(void* vk_instance, uint64_t* out_surface) const {
  if (!this->window_) {
    return hierro::NotInitialized("WindowImpl: window is null");
  }
  if (!vk_instance || !out_surface) {
    return hierro::InvalidArgument("WindowImpl: null Vulkan instance or output surface");
  }
  static_assert(sizeof(VkSurfaceKHR) <= sizeof(uint64_t));
  VkSurfaceKHR surface = nullptr;
  const auto result = glfwCreateWindowSurface(
    reinterpret_cast<VkInstance>(vk_instance),
    this->window_,
    nullptr,
    &surface
  );
  if (result != VK_SUCCESS) {
    return hierro::DeviceError(
      "WindowImpl: failed to create Vulkan surface: " + std::to_string(result)
    );
  }
  *out_surface = reinterpret_cast<uint64_t>(surface);
  return hierro::Ok();
}

void WindowImpl::drain_input(InputBatch& out) {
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
  out.text_inputs.insert(
    out.text_inputs.end(),
    this->pending_input_.text_inputs.begin(),
    this->pending_input_.text_inputs.end()
  );
  out.file_drops.insert(
    out.file_drops.end(),
    std::make_move_iterator(this->pending_input_.file_drops.begin()),
    std::make_move_iterator(this->pending_input_.file_drops.end())
  );
  this->pending_input_ = {};
}

bool WindowImpl::poll_gamepad(uint32_t index, GamepadState& out) const {
  if (!this->window_ || index >= kMaxGamepads) {
    return false;
  }
  const int joystick = GLFW_JOYSTICK_1 + int(index);
  if (!glfwJoystickIsGamepad(joystick)) {
    out = {};
    return false;
  }
  GLFWgamepadstate state {};
  if (!glfwGetGamepadState(joystick, &state)) {
    out = {};
    return false;
  }
  GamepadState next;
  next.connected = true;
  const char* name = glfwGetGamepadName(joystick);
  next.name = name ? name : "";
  for (size_t i = 0; i < next.buttons.size(); ++i) {
    next.buttons[i] = state.buttons[i] == GLFW_PRESS;
  }
  for (size_t i = 0; i < next.axes.size(); ++i) {
    next.axes[i] = state.axes[i];
  }
  out = std::move(next);
  return true;
}

std::string WindowImpl::clipboard_text() const {
  if (!this->window_) {
    return {};
  }
  const char* text = glfwGetClipboardString(this->window_);
  return text ? std::string(text) : std::string {};
}

void WindowImpl::set_clipboard_text(std::string_view text) {
  if (this->window_) {
    glfwSetClipboardString(this->window_, std::string(text).c_str());
  }
}

std::string_view WindowImpl::backend_name() const {
  return "glfw";
}

float WindowImpl::content_scale() const {
  return this->content_scale_vec().x;
}

glm::vec2 WindowImpl::content_scale_vec() const {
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

void WindowImpl::set_cursor_locked(bool locked) {
  if (locked == this->cursor_locked_) {
    return;
  }
  this->cursor_locked_ = locked;
  this->has_cursor_pos_ = false;
  if (!this->window_) {
    return;
  }
  glfwSetInputMode(this->window_, GLFW_CURSOR, locked ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
}

void WindowImpl::key_callback(::GLFWwindow* window, int key, int, int action, int) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  if (action == GLFW_RELEASE) {
    self->pending_input_.keys.push_back(KeyEvent { map_key(key), ButtonState::Released, false });
  } else if (action == GLFW_PRESS || action == GLFW_REPEAT) {
    self->pending_input_.keys.push_back(
      KeyEvent { map_key(key), ButtonState::Pressed, action == GLFW_REPEAT }
    );
  }
}

void WindowImpl::mouse_button_callback(::GLFWwindow* window, int button, int action, int) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
  if (!self || (action != GLFW_PRESS && action != GLFW_RELEASE)) {
    return;
  }
  self->pending_input_.mouse_buttons.push_back(
    MouseButtonEvent { map_mouse_button(button), map_button_state(action) }
  );
}

void WindowImpl::cursor_position_callback(::GLFWwindow* window, double x, double y) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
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

void WindowImpl::scroll_callback(::GLFWwindow* window, double dx, double dy) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  self->pending_input_.mouse_scrolls.push_back(MouseScrollEvent { float(dx), float(dy) });
}

void WindowImpl::char_callback(::GLFWwindow* window, unsigned int codepoint) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  self->pending_input_.text_inputs.push_back(TextInputEvent { codepoint });
}

void WindowImpl::drop_callback(::GLFWwindow* window, int count, const char** paths) {
  auto* self = static_cast<WindowImpl*>(glfwGetWindowUserPointer(window));
  if (!self) {
    return;
  }
  FileDropEvent event;
  for (int i = 0; i < count; ++i) {
    if (paths && paths[i]) {
      event.paths.emplace_back(paths[i]);
    }
  }
  if (!event.paths.empty()) {
    self->pending_input_.file_drops.push_back(std::move(event));
  }
}

Window::Window(std::shared_ptr<WindowImpl> impl) : impl_(std::move(impl)) {}

hierro::StatusOr<Window> Window::create(const WindowConfig& config) {
  HIERRO_ASSIGN_OR_RETURN(auto impl, WindowImpl::create(config));
  return Window(std::move(impl));
}

Extent2D Window::extent() const {
  return this->impl_ ? this->impl_->extent() : Extent2D {};
}

glm::vec2 Window::content_scale() const {
  return this->impl_ ? this->impl_->content_scale_vec() : glm::vec2(1.f);
}

bool Window::is_minimized() const {
  return this->impl_ ? this->impl_->is_minimized() : true;
}

bool Window::poll() {
  return this->impl_ && this->impl_->poll();
}

bool Window::consume_resized() {
  return this->impl_ && this->impl_->consume_resized();
}

void Window::drain_input(InputBatch& out) {
  if (this->impl_) {
    this->impl_->drain_input(out);
  }
}

bool Window::poll_gamepad(uint32_t index, GamepadState& out) const {
  return this->impl_ && this->impl_->poll_gamepad(index, out);
}

std::string Window::clipboard_text() const {
  return this->impl_ ? this->impl_->clipboard_text() : std::string {};
}

void Window::set_clipboard_text(std::string_view text) {
  if (this->impl_) {
    this->impl_->set_clipboard_text(text);
  }
}

void Window::set_cursor_locked(bool locked) {
  if (this->impl_) {
    this->impl_->set_cursor_locked(locked);
  }
}

std::shared_ptr<SurfaceProvider> Window::surface_provider() const {
  return std::static_pointer_cast<SurfaceProvider>(this->impl_);
}

} // namespace hierro
