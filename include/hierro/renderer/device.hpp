#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include "hierro/renderer/allocator.hpp"
#include <absl/status/statusor.h>

namespace hierro {

class Renderer;

class Device {
public:
  Device(Renderer* renderer_) : renderer(renderer_) {}

  static absl::StatusOr<std::unique_ptr<Device>> init(Renderer* renderer);

  vk::raii::PhysicalDevice physical_device = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue queue = nullptr;
  uint32_t queue_index = ~0;

  absl::StatusOr<uint32_t>
  find_memory_type(uint32_t type_filter, vk::MemoryPropertyFlags properties);

  vk::SampleCountFlagBits get_max_usable_sample_count();

  vk::SampleCountFlagBits get_msaa_samples() const {
    return this->msaa_samples;
  }

private:
  Renderer* renderer = nullptr;

  vk::SampleCountFlagBits msaa_samples = vk::SampleCountFlagBits::e1;

  std::vector<const char*> required_device_extension = {
    vk::KHRSwapchainExtensionName,
    vk::KHRSynchronization2ExtensionName,
    vk::KHRMaintenance5ExtensionName,
    vk::EXTDescriptorHeapExtensionName,
    vk::KHRBufferDeviceAddressExtensionName,
    vk::KHRShaderUntypedPointersExtensionName,
    "VK_KHR_unified_image_layouts",
    VK_EXT_DEVICE_FAULT_EXTENSION_NAME
  };

  absl::Status pick_physical_device();
  absl::Status create_logical_device();

  absl::StatusOr<bool> is_device_suitable(vk::raii::PhysicalDevice& device);
};
} // namespace hierro
