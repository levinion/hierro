#pragma once

#include <vk_mem_alloc.h>
#include "hierro/render/vulkan/device/allocator.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class GpuContext;
class Renderer;

class Image {
public:
  Image(GpuContext& gpu);
  Image(Renderer& renderer);

  static hierro::StatusOr<std::unique_ptr<Image>> init(GpuContext& gpu, vk::ImageCreateInfo info);
  static hierro::StatusOr<std::unique_ptr<Image>>
  init(Renderer& renderer, vk::ImageCreateInfo info);
  // Creates an aliasable image (VK_IMAGE_CREATE_ALIAS_BIT) bound to a shared
  // VMA allocation at `allocation_offset`. The allocation stays owned by the
  // caller and is freed only after every aliased Image is destroyed.
  static hierro::StatusOr<std::unique_ptr<Image>> init_aliased(
    GpuContext& gpu,
    vk::ImageCreateInfo info,
    VmaAllocation shared_allocation,
    vk::DeviceSize allocation_offset = 0
  );

  // Wraps an externally owned image (e.g. a swapchain image). No VMA
  // allocation: the owner destroys the handle.
  static hierro::StatusOr<std::unique_ptr<Image>>
  borrow(GpuContext& gpu, vk::Image image, vk::ImageViewCreateInfo image_view_info);
  static hierro::StatusOr<std::unique_ptr<Image>>
  borrow(Renderer& renderer, vk::Image image, vk::ImageViewCreateInfo image_view_info);
  // Borrows both the image and an already-created image view. Neither handle is
  // destroyed by Image.
  static hierro::StatusOr<std::unique_ptr<Image>> borrow_external(
    GpuContext& gpu,
    vk::Image image,
    vk::ImageView image_view,
    vk::ImageViewCreateInfo image_view_info
  );
  static hierro::StatusOr<std::unique_ptr<Image>> borrow_external(
    Renderer& renderer,
    vk::Image image,
    vk::ImageView image_view,
    vk::ImageViewCreateInfo image_view_info
  );

  ~Image();

  vk::Image image = nullptr;
  vk::raii::ImageView image_view = nullptr;
  vk::ImageView external_view = nullptr;
  vk::ImageViewCreateInfo image_view_info;

  vk::ImageView view_handle() const {
    const auto owned = static_cast<vk::ImageView>(*this->image_view);
    return owned != nullptr ? owned : this->external_view;
  }

private:
  explicit Image(vk::Image&& image) : image(image) {}

  GpuContext* gpu_ = nullptr;
  std::shared_ptr<Allocator> allocator_;
  VmaAllocation allocation_ = nullptr;
  VmaAllocationInfo alloc_info_;
  bool owns_allocation_ = true;
};

} // namespace hierro
