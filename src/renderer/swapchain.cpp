#include "hierro/renderer/swapchain.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Swapchain>> Swapchain::init(Renderer* renderer) {
  auto swapchain = std::make_unique<Swapchain>(renderer);
  RETURN_IF_ERROR(swapchain->init());
  return swapchain;
}

absl::Status Swapchain::init() {
  VK_ASSIGN_OR_RETURN(
    auto surface_capabilities,
    this->renderer->device->physical_device.getSurfaceCapabilitiesKHR(
      this->renderer->surface
    )
  );

  this->extent = this->choose_extent(surface_capabilities);

  auto min_image_count = this->choose_min_image_count(surface_capabilities);

  VK_ASSIGN_OR_RETURN(
    auto available_formats,
    this->renderer->device->physical_device.getSurfaceFormatsKHR(this->renderer->surface)
  );
  this->surface_format = this->choose_surface_format(available_formats);

  auto present_mode = this->choose_present_mode();

  auto swap_chain_create_info =
    vk::SwapchainCreateInfoKHR()
      .setSurface(this->renderer->surface)
      .setMinImageCount(min_image_count)
      .setImageFormat(this->surface_format.format)
      .setImageColorSpace(this->surface_format.colorSpace)
      .setImageExtent(this->extent)
      .setImageArrayLayers(1)
      .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment)
      .setImageSharingMode(vk::SharingMode::eExclusive)
      .setPreTransform(surface_capabilities.currentTransform)
      .setCompositeAlpha(vk::CompositeAlphaFlagBitsKHR::eOpaque)
      .setClipped(true)
      .setPresentMode(present_mode)
      .setOldSwapchain(nullptr);

  VK_ASSIGN_OR_RETURN(
    this->swapchain,
    this->renderer->device->device.createSwapchainKHR(swap_chain_create_info)
  );

  VK_ASSIGN_OR_RETURN(auto images_, this->swapchain.getImages());
  for (auto&& image_ : images_) {
    ASSIGN_OR_RETURN(
      auto image,
      Image::init(
        this->renderer,
        std::move(image_),
        vk::ImageViewCreateInfo()
          .setViewType(vk::ImageViewType::e2D)
          .setImage(image_)
          .setFormat(this->surface_format.format)
          .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
      )
    );
    this->images.emplace_back(std::move(image));
  }

  return absl::OkStatus();
}

vk::PresentModeKHR Swapchain::choose_present_mode() {
  return vk::PresentModeKHR::eFifo; // vsync; add Mailbox check if tearing needed
}

vk::Extent2D
Swapchain::choose_extent(vk::SurfaceCapabilitiesKHR const& capabilities) {
  if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max())
    return capabilities.currentExtent;

  auto [width, height] = this->renderer->window->get_frame_buffer_size();

  return { std::clamp<uint32_t>(
             width,
             capabilities.minImageExtent.width,
             capabilities.maxImageExtent.width
           ),
           std::clamp<uint32_t>(
             height,
             capabilities.minImageExtent.height,
             capabilities.maxImageExtent.height
           ) };
}

vk::SurfaceFormatKHR Swapchain::choose_surface_format(
  std::vector<vk::SurfaceFormatKHR>& available_formats
) {
  const auto format_it =
    std::ranges::find_if(available_formats, [](const auto& format) {
      return format.format == vk::Format::eB8G8R8A8Srgb
        && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
  return format_it != available_formats.end() ? *format_it
                                              : available_formats[0];
}

uint32_t Swapchain::choose_min_image_count(
  vk::SurfaceCapabilitiesKHR const& surface_capabilities
) {
  auto min_image_count = std::max(3u, surface_capabilities.minImageCount);
  if (
    (surface_capabilities.maxImageCount > 0)
    && (surface_capabilities.maxImageCount < min_image_count)
  ) {
    min_image_count = surface_capabilities.maxImageCount;
  }
  return min_image_count;
}

} // namespace hierro
