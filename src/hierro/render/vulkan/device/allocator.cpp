#include "hierro/render/vulkan/device/allocator.hpp"
#include <vulkan/vulkan.hpp>
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/render/vulkan/device/instance.hpp"
#include "hierro/core/base/status.hpp"

namespace hierro {

hierro::StatusOr<std::shared_ptr<Allocator>> Allocator::init(Instance& instance, Device& device) {
  auto alloc = std::make_shared<Allocator>();
  auto alloc_info = VmaAllocatorCreateInfo();
  alloc_info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
  alloc_info.physicalDevice = *device.physical_device;
  alloc_info.device = *device.device;
  alloc_info.pVulkanFunctions = nullptr;
  alloc_info.instance = *instance.instance;

  auto result = vmaCreateAllocator(&alloc_info, &alloc->allocator);

  if (result != VK_SUCCESS) {
    return hierro::DeviceError("failed to init VMA");
  }
  return alloc;
}

} // namespace hierro
