#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <string_view>
#include "hierro/status.hpp"

namespace hierro {

class Renderer;

class Device {
public:
  Device(Renderer& renderer_) : renderer_(&renderer_) {}

  static hierro::StatusOr<std::unique_ptr<Device>> init(Renderer& renderer_);

  vk::raii::PhysicalDevice physical_device = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue queue = nullptr;
  uint32_t queue_index = ~0;
  // Optional, not required: enabled opportunistically in
  // create_logical_device() when the GPU offers VK_EXT_device_fault.
  bool device_fault_enabled = false;
  // True when VK_EXT_debug_utils is enabled (Debug build + available).
  bool debug_utils_enabled = false;

  // Attaches a name to a Vulkan object for validation/RenderDoc. No-op when
  // debug_utils_enabled is false or the handle is null.
  void set_name(vk::ObjectType type, uint64_t handle, std::string_view name) const;

  void set_name(vk::Image image, std::string_view name) const {
    this->set_name(vk::ObjectType::eImage, to_handle(image), name);
  }

  void set_name(vk::ImageView view, std::string_view name) const {
    this->set_name(vk::ObjectType::eImageView, to_handle(view), name);
  }

  void set_name(vk::Buffer buffer, std::string_view name) const {
    this->set_name(vk::ObjectType::eBuffer, to_handle(buffer), name);
  }

  void set_name(vk::Pipeline pipeline, std::string_view name) const {
    this->set_name(vk::ObjectType::ePipeline, to_handle(pipeline), name);
  }

  void set_name(vk::CommandBuffer command_buffer, std::string_view name) const {
    this->set_name(vk::ObjectType::eCommandBuffer, to_handle(command_buffer), name);
  }

private:
  template<typename Handle>
  static uint64_t to_handle(Handle handle) {
    return reinterpret_cast<uint64_t>(static_cast<typename Handle::CType>(handle));
  }

  Renderer* renderer_ = nullptr;

  // VK_EXT_device_fault is intentionally omitted: optional, see above.
  std::vector<const char*> required_device_extension_ = {
    vk::KHRSwapchainExtensionName,           vk::KHRSynchronization2ExtensionName,
    vk::KHRMaintenance5ExtensionName,        vk::EXTDescriptorHeapExtensionName,
    vk::KHRBufferDeviceAddressExtensionName, vk::KHRShaderUntypedPointersExtensionName,
    "VK_KHR_unified_image_layouts"
  };

  hierro::Status pick_physical_device();
  hierro::Status create_logical_device();

  hierro::StatusOr<bool> is_device_suitable(vk::raii::PhysicalDevice& device);
};
} // namespace hierro
