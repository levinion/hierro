#pragma once

#include <absl/status/statusor.h>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/image.hpp"

namespace hierro {

class Renderer;

class Swapchain {
public:
  Swapchain(Renderer* renderer) : renderer(renderer) {}

  static absl::StatusOr<std::unique_ptr<Swapchain>> init(Renderer* renderer);

  vk::raii::SwapchainKHR swapchain = nullptr;
  Renderer* renderer;

  std::vector<std::unique_ptr<Image>> images;
  vk::Extent2D extent;
  vk::SurfaceFormatKHR surface_format;

private:
  absl::Status init();

  vk::PresentModeKHR choose_present_mode(
    std::vector<vk::PresentModeKHR> const& available_present_modes
  );

  vk::Extent2D choose_extent(vk::SurfaceCapabilitiesKHR const& capabilities);

  vk::SurfaceFormatKHR
  choose_surface_format(std::vector<vk::SurfaceFormatKHR>& available_formats);

  uint32_t choose_min_image_count(
    vk::SurfaceCapabilitiesKHR const& surface_capabilities
  );
};
} // namespace hierro
