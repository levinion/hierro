#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/renderer_internal.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include <format>

namespace hierro {
namespace {
  vk::ImageAspectFlags aspect_flags_for(const vk::ImageCreateInfo& info) {
    if (
      (info.usage & vk::ImageUsageFlagBits::eDepthStencilAttachment)
      || is_depth_vk_format(info.format)
    ) {
      return vk::ImageAspectFlagBits::eDepth;
    }
    return vk::ImageAspectFlagBits::eColor;
  }

  vk::ImageViewCreateInfo image_view_create_info(
    vk::Image image,
    const vk::ImageCreateInfo& info
  ) {
    const bool cubemap = (info.flags & vk::ImageCreateFlagBits::eCubeCompatible)
      == vk::ImageCreateFlagBits::eCubeCompatible;
    const uint32_t layer_count = cubemap ? info.arrayLayers : 1u;
    return vk::ImageViewCreateInfo()
      .setImage(image)
      .setViewType(cubemap ? vk::ImageViewType::eCube : vk::ImageViewType::e2D)
      .setFormat(info.format)
      .setSubresourceRange(
        { aspect_flags_for(info), 0, info.mipLevels, 0, layer_count }
      );
  }
} // namespace

Image::Image(GpuContext& gpu) : gpu_(&gpu), allocator_(gpu.allocator) {}

hierro::StatusOr<std::unique_ptr<Image>> Image::init(GpuContext& gpu, vk::ImageCreateInfo info) {
  auto image = std::make_unique<Image>(gpu);

  // Let VMA choose dedicated allocation only when Vulkan/device requirements recommend it.
  auto alloc_info = VmaAllocationCreateInfo();
  alloc_info.usage = VMA_MEMORY_USAGE_AUTO;

  VkImage vk_image;

  auto result = vmaCreateImage(
    image->allocator_->allocator,
    info,
    &alloc_info,
    &vk_image,
    &image->allocation_,
    &image->alloc_info_
  );

  if (result != VK_SUCCESS) {
    return hierro::ResourceExhausted(
      std::format(
        "failed to alloc image: result {} format {} extent {}x{} samples {}",
        (int)result,
        (int)info.format,
        info.extent.width,
        info.extent.height,
        (int)info.samples
      )
    );
  }

  image->image = vk::Image(vk_image);
  image->image_view_info = image_view_create_info(image->image, info);

  VK_ASSIGN_OR_RETURN(
    image->image_view,
    gpu.device->device.createImageView(image->image_view_info)
  );

  return image;
}

hierro::StatusOr<std::unique_ptr<Image>> Image::init_aliased(
  GpuContext& gpu,
  vk::ImageCreateInfo info,
  VmaAllocation shared_allocation,
  vk::DeviceSize allocation_offset
) {
  if (!shared_allocation) {
    return hierro::InvalidArgument("Image::init_aliased: null shared allocation");
  }
  auto image = std::make_unique<Image>(gpu);
  info.flags |= vk::ImageCreateFlagBits::eAlias;
  const VkImageCreateInfo raw_info = static_cast<VkImageCreateInfo>(info);
  const vk::Device device = *gpu.device->device;
  VkImage vk_image = VK_NULL_HANDLE;
  const VkResult result = vkCreateImage(
    static_cast<VkDevice>(device),
    &raw_info,
    nullptr,
    &vk_image
  );
  if (result != VK_SUCCESS) {
    return hierro::ResourceExhausted(
      std::format(
        "failed to create aliased image: result {} format {} extent {}x{} samples {}",
        (int)result,
        (int)info.format,
        info.extent.width,
        info.extent.height,
        (int)info.samples
      )
    );
  }
  const VkResult bind_result = vmaBindImageMemory2(
    image->allocator_->allocator,
    shared_allocation,
    allocation_offset,
    vk_image,
    nullptr
  );
  if (bind_result != VK_SUCCESS) {
    vkDestroyImage(static_cast<VkDevice>(device), vk_image, nullptr);
    return hierro::DeviceError(
      std::format("failed to bind aliased image memory: result {}", (int)bind_result)
    );
  }
  image->image = vk::Image(vk_image);
  image->allocation_ = shared_allocation;
  image->owns_allocation_ = false;
  image->image_view_info = image_view_create_info(image->image, info);
  VK_ASSIGN_OR_RETURN(
    image->image_view,
    gpu.device->device.createImageView(image->image_view_info)
  );
  return image;
}

hierro::StatusOr<std::unique_ptr<Image>>
Image::borrow(GpuContext& gpu, vk::Image image, vk::ImageViewCreateInfo image_view_info_) {
  auto image_ = std::unique_ptr<Image>(new Image(std::move(image)));
  VK_ASSIGN_OR_RETURN(image_->image_view, gpu.device->device.createImageView(image_view_info_));
  image_->image_view_info = image_view_info_;
  return image_;
}

hierro::StatusOr<std::unique_ptr<Image>> Image::borrow_external(
  GpuContext& gpu,
  vk::Image image,
  vk::ImageView image_view,
  vk::ImageViewCreateInfo image_view_info_
) {
  if (!image || !image_view) {
    return hierro::InvalidArgument("Image::borrow_external: null image or view");
  }
  auto image_ = std::unique_ptr<Image>(new Image(std::move(image)));
  image_->external_view = image_view;
  image_->image_view_info = image_view_info_;
  return image_;
}

hierro::StatusOr<std::unique_ptr<Image>> Image::borrow_external(
  Renderer& renderer,
  vk::Image image,
  vk::ImageView image_view,
  vk::ImageViewCreateInfo image_view_info
) {
  return borrow_external(RendererInternal::gpu(renderer), image, image_view, image_view_info);
}

Image::~Image() {
  this->image_view = nullptr; // destroy view before image
  if (!this->image || !this->allocator_) {
    return;
  }
  if (this->owns_allocation_) {
    vmaDestroyImage(this->allocator_->allocator, this->image, this->allocation_);
    return;
  }
  // Aliased image: the shared VmaAllocation is owned by the graph/pool and
  // freed only after every image bound to it is destroyed.
  if (this->gpu_ && this->gpu_->device) {
    const vk::Device device = *this->gpu_->device->device;
    vkDestroyImage(static_cast<VkDevice>(device), static_cast<VkImage>(this->image), nullptr);
  }
  this->image = nullptr;
}

} // namespace hierro
