#pragma once

#include <vk_mem_alloc.h>
#include "hierro/renderer/allocator.hpp"
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class Image {
public:
  Image(vk::Image&& image) : image(image) {}

  Image(Renderer* renderer);

  static absl::StatusOr<std::unique_ptr<Image>>
  init(Renderer* renderer, vk::ImageCreateInfo info);

  static absl::StatusOr<std::unique_ptr<Image>> init(
    Renderer* renderer,
    vk::ImageCreateInfo image_info,
    vk::ImageViewCreateInfo image_view_info
  );

  static absl::StatusOr<std::unique_ptr<Image>> init(
    Renderer* renderer,
    vk::Image&& image,
    vk::ImageViewCreateInfo image_view_info
  );

  ~Image();

  vk::Image image = nullptr;
  vk::raii::ImageView image_view = nullptr;
  vk::ImageViewCreateInfo image_view_info;

private:
  Renderer* renderer = nullptr;
  std::shared_ptr<Allocator> allocator;
  VmaAllocation allocation = nullptr;
  VmaAllocationInfo alloc_info;
};

} // namespace hierro
