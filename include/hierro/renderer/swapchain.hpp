#pragma once

#include "hierro/status.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/image.hpp"

namespace hierro {

class Renderer;

class Swapchain {
public:
  Swapchain(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<Swapchain>> init(Renderer& renderer);

  vk::raii::SwapchainKHR swapchain = nullptr;
  Renderer* renderer_ = nullptr;

  std::vector<std::unique_ptr<Image>> images;
  vk::Extent2D extent;
  vk::SurfaceFormatKHR surface_format;

private:
  hierro::Status init();

  vk::PresentModeKHR choose_present_mode();

  vk::Extent2D choose_extent(vk::SurfaceCapabilitiesKHR const& capabilities);

  hierro::StatusOr<vk::SurfaceFormatKHR>
  choose_surface_format(const std::vector<vk::SurfaceFormatKHR>& available_formats);

  uint32_t choose_min_image_count(vk::SurfaceCapabilitiesKHR const& surface_capabilities);
};
} // namespace hierro
