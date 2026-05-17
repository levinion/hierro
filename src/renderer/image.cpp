#include "hierro/renderer/image.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Image>> Image::init(
  std::shared_ptr<Allocator> allocator,
  const VkImageCreateInfo* image_info
) {
  auto image = std::make_unique<Image>();
  image->allocator = allocator;

  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  VkImage vk_image;

  auto result = vmaCreateImage(
    allocator->allocator,
    image_info,
    &alloc_info,
    &vk_image,
    &image->allocation,
    image->alloc_info
  );

  if (result != VK_SUCCESS) {
    return absl::InternalError("failed to alloc image");
  }

  image->image = vk::Image(vk_image);

  return image;
}

Image::~Image() {
  if (this->image)
    this->allocator->destroy(this->image, this->allocation);
  if (this->alloc_info)
    delete this->alloc_info;
}

} // namespace hierro
