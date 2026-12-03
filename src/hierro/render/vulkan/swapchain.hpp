#pragma once

#include "hierro/core/status.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/vulkan/image.hpp"

namespace hierro {

class GpuContext;

class Swapchain {
public:
  explicit Swapchain(GpuContext& gpu) : gpu_(&gpu) {}

  static hierro::StatusOr<std::unique_ptr<Swapchain>> init(GpuContext& gpu);

  vk::raii::SwapchainKHR swapchain = nullptr;
  GpuContext* gpu_ = nullptr;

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
