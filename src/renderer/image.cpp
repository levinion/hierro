#include "hierro/renderer/image.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {

Image::Image(Renderer* renderer) :
  renderer(renderer),
  allocator(renderer->allocator) {}

absl::StatusOr<std::unique_ptr<Image>>
Image::init(Renderer* renderer, vk::ImageCreateInfo info) {
  auto image = std::make_unique<Image>(renderer);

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
    return absl::InternalError("failed to alloc image");
  }

  image->image = vk::Image(vk_image);

  // get aspect_flags from usage
  vk::ImageAspectFlags aspect_flags = vk::ImageAspectFlagBits::eColor;
  if (
    (info.usage & vk::ImageUsageFlagBits::eDepthStencilAttachment)
    || info.format == vk::Format::eD32Sfloat
    || info.format == vk::Format::eD24UnormS8Uint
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
    renderer->device->device.createImageView(image->image_view_info)
  );

  return image;
}

absl::StatusOr<std::unique_ptr<Image>> Image::init(
  Renderer* renderer,
  vk::Image&& image,
  vk::ImageViewCreateInfo image_view_info
) {
  auto image_ = std::make_unique<Image>(std::move(image));
  VK_ASSIGN_OR_RETURN(
    image_->image_view,
    renderer->device->device.createImageView(image_view_info)
  );
  image_->image_view_info = image_view_info;
  return image_;
}

Image::~Image() {
  // must destroy view before image (RAII view destroyed after body, so clear explicitly first)
  this->image_view = nullptr;
  if (this->image && this->allocator)
    vmaDestroyImage(this->allocator->allocator, this->image, this->allocation);
}

} // namespace hierro
