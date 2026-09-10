#pragma once

#include <vk_mem_alloc.h>
#include "hierro/renderer/allocator.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class Image {
public:
  Image(Renderer& renderer_);

  static hierro::StatusOr<std::unique_ptr<Image>>
  init(Renderer& renderer_, vk::ImageCreateInfo info);

  // Wraps an externally owned image (e.g. a swapchain image). No VMA
  // allocation: the owner destroys the handle.
  static hierro::StatusOr<std::unique_ptr<Image>>
  borrow(Renderer& renderer_, vk::Image image, vk::ImageViewCreateInfo image_view_info);

  ~Image();

  vk::Image image = nullptr;
  vk::raii::ImageView image_view = nullptr;
  vk::ImageViewCreateInfo image_view_info;
  vk::Format format = vk::Format::eUndefined;

private:
  explicit Image(vk::Image&& image) : image(image) {}

  std::shared_ptr<Allocator> allocator_;
  VmaAllocation allocation_ = nullptr;
  VmaAllocationInfo alloc_info_;
};

} // namespace hierro
