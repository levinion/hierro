#pragma once

#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "hierro/core/base/status.hpp"

namespace hierro {

class Instance;
class SurfaceProvider;

// How descriptor access is encoded in shaders.
//   eDescriptorHeap: VK_EXT_descriptor_heap + VK_KHR_shader_untyped_pointers
//                    (Vulkan 1.4; Linux/Windows drivers).
//   eBindlessSet:    standard Vulkan 1.2/1.3 descriptor-indexing set
//                    (macOS KosmicKrisp/MoltenVK and other older devices).
enum class BindingModel {
  eDescriptorHeap,
  eBindlessSet,
};

struct DeviceSupport;

struct DeviceInitOptions {
  std::vector<std::string> extra_device_extensions;
  std::vector<std::string> optional_device_extensions;
  std::function<bool(vk::PhysicalDevice)> physical_device_selector;
};

class Device {
public:
  Device(Instance& instance, VkSurfaceKHR surface, DeviceInitOptions options = {});
  ~Device();

  static hierro::StatusOr<std::unique_ptr<Device>> init(Instance& instance, VkSurfaceKHR surface);
  static hierro::StatusOr<std::unique_ptr<Device>>
  init(Instance& instance, VkSurfaceKHR surface, DeviceInitOptions options);
  // Selects a physical device first, then lets the host create a surface for
  // that device before logical-device creation.
  static hierro::StatusOr<std::unique_ptr<Device>>
  init_with_surface_provider(Instance& instance, const SurfaceProvider& provider);

  vk::raii::PhysicalDevice physical_device = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue queue = nullptr;
  uint32_t queue_index = ~0;
  BindingModel binding_model = BindingModel::eDescriptorHeap;
  // VK_KHR_portability_subset must be enabled when the driver exposes it.
  bool portability_subset_enabled = false;
  // Enabled only when the device supports fillModeNonSolid.
  bool fill_mode_non_solid_enabled = false;
  // Enabled only when VK_EXT_device_fault is available.
  bool device_fault_enabled = false;
  // Optional hardware ray-query support (VK_KHR_acceleration_structure + VK_KHR_ray_query).
  bool ray_query_enabled = false;
  // Vulkan 1.2 timeline semaphores were enabled on the logical device.
  bool timeline_semaphore_enabled = false;
  bool multi_draw_indirect_enabled = false;
  bool draw_indirect_first_instance_enabled = false;
  bool draw_indirect_count_enabled = false;
  bool acceleration_structure_update_after_bind = false;
  bool has_extension(std::string_view name) const;
  // No-op without debug utils or for a null handle.
  void set_name(vk::ObjectType type, uint64_t handle, std::string_view name) const;

  void set_name(vk::Image image, std::string_view name) const {
    this->set_name(vk::ObjectType::eImage, nativeValue(image), name);
  }

  void set_name(vk::ImageView view, std::string_view name) const {
    this->set_name(vk::ObjectType::eImageView, nativeValue(view), name);
  }

  void set_name(vk::Buffer buffer, std::string_view name) const {
    this->set_name(vk::ObjectType::eBuffer, nativeValue(buffer), name);
  }

  VkSurfaceKHR surface_handle() const {
    return this->surface_;
  }

  void set_name(vk::Pipeline pipeline, std::string_view name) const {
    this->set_name(vk::ObjectType::ePipeline, nativeValue(pipeline), name);
  }

  void set_name(vk::CommandBuffer command_buffer, std::string_view name) const {
    this->set_name(vk::ObjectType::eCommandBuffer, nativeValue(command_buffer), name);
  }

private:
  template<typename Handle>
  static uint64_t nativeValue(Handle handle) {
    return reinterpret_cast<uint64_t>(static_cast<typename Handle::CType>(handle));
  }

  Instance* instance_ = nullptr;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  DeviceInitOptions options_ {};
  std::unique_ptr<DeviceSupport> support_;
  std::vector<std::string> enabled_extra_extensions_;

  // Core-only extensions live here. Synchronization2, buffer device address,
  // maintenance5 and the descriptor-heap extensions are negotiated per binding
  // model in create_logical_device().
  std::vector<const char*> required_device_extension_ = { vk::KHRSwapchainExtensionName };

  hierro::Status pick_physical_device();
  hierro::Status create_logical_device();
};
} // namespace hierro
