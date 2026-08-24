#include "hierro/renderer/allocator.hpp"
#include <vulkan/vulkan.hpp>
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"

namespace hierro {

absl::StatusOr<std::shared_ptr<Allocator>> Allocator::init(Renderer* renderer) {
  auto alloc = std::make_shared<Allocator>(renderer);
  auto alloc_info = VmaAllocatorCreateInfo();
  alloc_info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
  alloc_info.physicalDevice = *renderer->device->physical_device;
  alloc_info.device = *renderer->device->device;
  alloc_info.pVulkanFunctions = nullptr;
  alloc_info.instance = *renderer->instance->instance;

  auto result = vmaCreateAllocator(&alloc_info, &alloc->allocator);

  if (result != VK_SUCCESS) {
    return absl::InternalError("failed to init VMA");
  }
  return alloc;
}

} // namespace hierro
