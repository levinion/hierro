#pragma once

#include <GLFW/glfw3.h>
#include <absl/status/statusor.h>
#include <memory>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class Application;

class Window {
public:
  static absl::StatusOr<std::unique_ptr<Window>> init(Application* app);
  bool poll();
  ~Window();

  [[nodiscard]] std::pair<int, int> get_frame_buffer_size();

  absl::StatusOr<vk::raii::SurfaceKHR>
  create_surface(vk::raii::Instance& instance);

  absl::StatusOr<std::vector<const char*>> get_extensions();

  GLFWwindow* window;
};

} // namespace hierro
