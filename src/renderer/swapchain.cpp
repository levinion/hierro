#include "hierro/renderer/swapchain.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include <algorithm>
#include <limits>

namespace hierro {

hierro::StatusOr<std::unique_ptr<Swapchain>> Swapchain::init(Renderer& renderer) {
  auto swapchain = std::make_unique<Swapchain>(renderer);
  RETURN_IF_ERROR(swapchain->init());
  return swapchain;
}

hierro::Status Swapchain::init() {
  VK_ASSIGN_OR_RETURN(
    auto surface_capabilities,
    this->renderer_->device->physical_device.getSurfaceCapabilitiesKHR(this->renderer_->surface)
  );

  this->extent = this->choose_extent(surface_capabilities);
  if (this->extent.width == 0 || this->extent.height == 0) {
    return hierro::FailedPrecondition("Swapchain::init: surface has zero drawable extent");
  }
  if (!(surface_capabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eColorAttachment)) {
    return hierro::Unsupported("Swapchain::init: surface images cannot be color attachments");
  }
  vk::CompositeAlphaFlagBitsKHR composite_alpha = vk::CompositeAlphaFlagBitsKHR::eOpaque;
  if (!(surface_capabilities.supportedCompositeAlpha & composite_alpha)) {
    const vk::CompositeAlphaFlagBitsKHR candidates[] = {
      vk::CompositeAlphaFlagBitsKHR::ePreMultiplied,
      vk::CompositeAlphaFlagBitsKHR::ePostMultiplied,
      vk::CompositeAlphaFlagBitsKHR::eInherit,
    };
    auto candidate = std::ranges::find_if(candidates, [&](auto flag) {
      return (surface_capabilities.supportedCompositeAlpha & flag) != vk::CompositeAlphaFlagsKHR {};
    });
    if (candidate == std::end(candidates)) {
      return hierro::Unsupported("Swapchain::init: surface has no supported composite alpha mode");
    }
    composite_alpha = *candidate;
  }

  auto min_image_count = this->choose_min_image_count(surface_capabilities);

  VK_ASSIGN_OR_RETURN(
    auto available_formats,
    this->renderer_->device->physical_device.getSurfaceFormatsKHR(this->renderer_->surface)
  );
  ASSIGN_OR_RETURN(this->surface_format, this->choose_surface_format(available_formats));

  auto present_mode = this->choose_present_mode();

  auto swap_chain_create_info = vk::SwapchainCreateInfoKHR()
                                  .setSurface(this->renderer_->surface)
                                  .setMinImageCount(min_image_count)
                                  .setImageFormat(this->surface_format.format)
                                  .setImageColorSpace(this->surface_format.colorSpace)
                                  .setImageExtent(this->extent)
                                  .setImageArrayLayers(1)
                                  .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment)
                                  .setImageSharingMode(vk::SharingMode::eExclusive)
                                  .setPreTransform(surface_capabilities.currentTransform)
                                  .setCompositeAlpha(composite_alpha)
                                  .setClipped(true)
                                  .setPresentMode(present_mode)
                                  .setOldSwapchain(nullptr);

  VK_ASSIGN_OR_RETURN(
    this->swapchain,
    this->renderer_->device->device.createSwapchainKHR(swap_chain_create_info)
  );

  VK_ASSIGN_OR_RETURN(auto images_, this->swapchain.getImages());
  for (auto&& image_ : images_) {
    ASSIGN_OR_RETURN(
      auto image,
      Image::borrow(
        *this->renderer_,
        image_,
        vk::ImageViewCreateInfo()
          .setViewType(vk::ImageViewType::e2D)
          .setImage(image_)
          .setFormat(this->surface_format.format)
          .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
      )
    );
    this->images.emplace_back(std::move(image));
    const auto index = this->images.size() - 1;
    this->renderer_->device->set_name(
      this->images[index]->image,
      "swapchain:" + std::to_string(index)
    );
  }

  return hierro::Ok();
}

vk::PresentModeKHR Swapchain::choose_present_mode() {
  return vk::PresentModeKHR::eFifo; // vsync; add Mailbox check if tearing needed
}

vk::Extent2D Swapchain::choose_extent(vk::SurfaceCapabilitiesKHR const& capabilities) {
  vk::Extent2D ext;
  if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
    ext = capabilities.currentExtent;
  } else {
    // get_extent() is unusable here — the swapchain is still null.
    uint32_t width = 800;
    uint32_t height = 600;
    if (this->renderer_->canvas) {
      width = this->renderer_->canvas->extent().width;
      height = this->renderer_->canvas->extent().height;
    }
    ext.width = std::clamp<uint32_t>(
      width,
      capabilities.minImageExtent.width,
      capabilities.maxImageExtent.width
    );
    ext.height = std::clamp<uint32_t>(
      height,
      capabilities.minImageExtent.height,
      capabilities.maxImageExtent.height
    );
  }
  return ext;
}

hierro::StatusOr<vk::SurfaceFormatKHR>
Swapchain::choose_surface_format(const std::vector<vk::SurfaceFormatKHR>& available_formats) {
  if (available_formats.empty()) {
    return hierro::Unsupported("choose_surface_format: device reports no surface formats");
  }
  vk::Format preferred = vk::Format::eB8G8R8A8Srgb;
  if (this->renderer_->canvas) {
    preferred = this->renderer_->canvas->preferred_format();
  }
  if (available_formats.size() == 1 && available_formats[0].format == vk::Format::eUndefined) {
    return vk::SurfaceFormatKHR(preferred, available_formats[0].colorSpace);
  }
  const auto format_it = std::ranges::find_if(available_formats, [&](const auto& format) {
    return format.format == preferred && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
  });
  return format_it != available_formats.end() ? *format_it : available_formats[0];
}

uint32_t Swapchain::choose_min_image_count(vk::SurfaceCapabilitiesKHR const& surface_capabilities) {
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
