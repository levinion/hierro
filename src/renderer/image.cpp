#include "hierro/renderer/image.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include <format>

namespace hierro {

Image::Image(Renderer* renderer_) :
  renderer(renderer_),
  allocator(renderer_->allocator) {}

absl::StatusOr<std::unique_ptr<Image>>
Image::init(Renderer* renderer_, vk::ImageCreateInfo info) {
  auto image = std::make_unique<Image>(renderer_);

  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  VkImage vk_image;

  auto result = vmaCreateImage(
    image->allocator->allocator,
    info,
    &alloc_info,
    &vk_image,
    &image->allocation,
    &image->alloc_info
  );

  if (result != VK_SUCCESS) {
    return absl::InternalError(std::format(
      "failed to alloc image: result {} format {} extent {}x{} samples {}",
      (int)result,
      (int)info.format,
      info.extent.width,
      info.extent.height,
      (int)info.samples
    ));
  }

  image->image = vk::Image(vk_image);
  image->samples = info.samples;
  image->format = info.format;

  vk::ImageAspectFlags aspect_flags = vk::ImageAspectFlagBits::eColor;
  if (
    (info.usage & vk::ImageUsageFlagBits::eDepthStencilAttachment)
    || is_depth_vk_format(info.format)
  ) {
    aspect_flags = vk::ImageAspectFlagBits::eDepth;
  }

  image->image_view_info =
    vk::ImageViewCreateInfo()
      .setImage(image->image)
      .setViewType(vk::ImageViewType::e2D)
      .setFormat(info.format)
      .setSubresourceRange({ aspect_flags, 0, info.mipLevels, 0, 1 });

  VK_ASSIGN_OR_RETURN(
    image->image_view,
    renderer_->device->device.createImageView(image->image_view_info)
  );

  return image;
}

absl::StatusOr<std::unique_ptr<Image>> Image::init(
  Renderer* renderer_,
  vk::Image&& image,
  vk::ImageViewCreateInfo image_view_info_
) {
  auto image_ = std::make_unique<Image>(std::move(image));
  VK_ASSIGN_OR_RETURN(
    image_->image_view,
    renderer_->device->device.createImageView(image_view_info_)
  );
  image_->image_view_info = image_view_info_;
  image_->format = image_view_info_.format;
  image_->samples = vk::SampleCountFlagBits::e1;
  return image_;
}

Image::~Image() {
  this->image_view = nullptr; // destroy view before image
  if (this->image && this->allocator)
    vmaDestroyImage(this->allocator->allocator, this->image, this->allocation);
}

} // namespace hierro
