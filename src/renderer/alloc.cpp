#include "hierro/renderer/alloc.hpp"
#include "hierro/renderer/renderer.hpp"
#include <vulkan/vulkan.hpp>

namespace hierro {

absl::StatusOr<std::shared_ptr<Allocator>> Allocator::init(Renderer* renderer) {
  auto alloc = std::make_shared<Allocator>();

  auto alloc_info = VmaAllocatorCreateInfo();
  alloc_info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
  alloc_info.physicalDevice = *renderer->physical_device;
  alloc_info.device = *renderer->device;
  alloc_info.pVulkanFunctions = nullptr;
  alloc_info.instance = *renderer->instance;

  auto result = vmaCreateAllocator(&alloc_info, &alloc->allocator);

  if (result != VK_SUCCESS) {
    return absl::InternalError("failed to init VMA");
  }
  return alloc;
}

void Allocator::destroy(vk::Buffer buffer, VmaAllocation allocation) {
  vmaDestroyBuffer(this->allocator, buffer, allocation);
}

void Allocator::destroy(vk::Image image, VmaAllocation allocation) {
  vmaDestroyImage(this->allocator, image, allocation);
}

} // namespace hierro
