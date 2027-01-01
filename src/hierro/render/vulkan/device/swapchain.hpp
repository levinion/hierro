#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/render/app/present_mode.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/render/vulkan/resource/image.hpp"

namespace hierro {

class GpuContext;

class Swapchain {
public:
  explicit Swapchain(GpuContext& gpu, PresentMode present_mode = PresentMode::eFifo) :
    gpu_(&gpu),
    requested_present_mode_(present_mode) {}

  static hierro::StatusOr<std::unique_ptr<Swapchain>>
  init(GpuContext& gpu, PresentMode present_mode = PresentMode::eFifo);

  vk::raii::SwapchainKHR swapchain = nullptr;
  GpuContext* gpu_ = nullptr;

  std::vector<std::unique_ptr<Image>> images;
  vk::Extent2D extent;
  vk::SurfaceFormatKHR surface_format;

private:
  hierro::Status init();

  hierro::StatusOr<vk::PresentModeKHR> choose_present_mode();

  vk::Extent2D choose_extent(vk::SurfaceCapabilitiesKHR const& capabilities);

  hierro::StatusOr<vk::SurfaceFormatKHR>
  choose_surface_format(const std::vector<vk::SurfaceFormatKHR>& available_formats);

  uint32_t choose_min_image_count(vk::SurfaceCapabilitiesKHR const& surface_capabilities);

  PresentMode requested_present_mode_ = PresentMode::eFifo;
  std::vector<vk::PresentModeKHR> available_present_modes_;
  vk::PresentModeKHR selected_present_mode_ = vk::PresentModeKHR::eFifo;
};
} // namespace hierro
