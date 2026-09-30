#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include "hierro/renderer/device.hpp"
#include <algorithm>
#include <cstring>
#include <string_view>
#include <vector>

namespace hierro {

namespace {
  // Headless devices need no swapchain extension.
  bool skip_for_headless(std::string_view ext, bool headless) {
    return headless && ext == vk::KHRSwapchainExtensionName;
  }

  // Shared core/engine feature chain; ray-query and fault extensions are optional.
  struct DeviceFeatures {
    vk::PhysicalDeviceFeatures2 features2 = vk::PhysicalDeviceFeatures2().setFeatures(
      vk::PhysicalDeviceFeatures().setSamplerAnisotropy(vk::True).setSampleRateShading(vk::True)
    );
    vk::PhysicalDeviceVulkan14Features v14 =
      vk::PhysicalDeviceVulkan14Features().setMaintenance5(vk::True);
    vk::PhysicalDeviceVulkan13Features v13 =
      vk::PhysicalDeviceVulkan13Features().setDynamicRendering(vk::True).setSynchronization2(
        vk::True
      );
    vk::PhysicalDeviceVulkan12Features v12 = vk::PhysicalDeviceVulkan12Features()
                                               .setRuntimeDescriptorArray(vk::True)
                                               .setBufferDeviceAddress(vk::True);
    vk::PhysicalDeviceVulkan11Features v11 =
      vk::PhysicalDeviceVulkan11Features().setShaderDrawParameters(vk::True);
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT ext_dynamic =
      vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT().setExtendedDynamicState(vk::True);
    vk::PhysicalDeviceDescriptorHeapFeaturesEXT heap =
      vk::PhysicalDeviceDescriptorHeapFeaturesEXT().setDescriptorHeap(vk::True);
    vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR untyped =
      vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR().setShaderUntypedPointers(vk::True);
    vk::PhysicalDeviceAccelerationStructureFeaturesKHR acceleration_structure;
    vk::PhysicalDeviceRayQueryFeaturesKHR ray_query;
    vk::PhysicalDeviceFaultFeaturesEXT fault =
      vk::PhysicalDeviceFaultFeaturesEXT().setDeviceFault(vk::True);
  };
} // namespace

hierro::StatusOr<std::unique_ptr<Device>> Device::init(Renderer& renderer) {
  auto device = std::make_unique<Device>(renderer);
  RETURN_IF_ERROR(device->pick_physical_device());
  RETURN_IF_ERROR(device->create_logical_device());
  return device;
}

hierro::Status Device::pick_physical_device() {
  VK_ASSIGN_OR_RETURN(
    auto physical_devices,
    this->renderer_->instance->instance.enumeratePhysicalDevices()
  );
  if (physical_devices.empty()) {
    return hierro::Unsupported("failed to find GPUs with Vulkan support!");
  }
  for (auto& device : physical_devices) {
    ASSIGN_OR_RETURN(auto suitable, is_device_suitable(device));
    if (suitable) {
      this->physical_device = device;
      return hierro::Ok();
    }
  }
  return hierro::Unsupported("failed to find a suitable GPU!");
}

hierro::Status Device::create_logical_device() {
  std::vector<vk::QueueFamilyProperties> queue_family_properties =
    this->physical_device.getQueueFamilyProperties();

  for (uint32_t qfp_index = 0; qfp_index < queue_family_properties.size(); qfp_index++) {
    const auto required_queues =
      vk::QueueFlags(vk::QueueFlagBits::eGraphics) | vk::QueueFlagBits::eCompute;
    if ((queue_family_properties[qfp_index].queueFlags & required_queues) == required_queues) {
      if (!this->renderer_->has_surface()) {
        this->queue_index = qfp_index;
        break;
      }
      VK_ASSIGN_OR_RETURN(
        auto is_surface_supported,
        this->physical_device.getSurfaceSupportKHR(qfp_index, this->renderer_->surface)
      );
      if (is_surface_supported) {
        this->queue_index = qfp_index;
        break;
      }
    }
  }
  if (this->queue_index == static_cast<uint32_t>(~0)) {
    return hierro::Unsupported(
      this->renderer_->has_surface()
        ? "Could not find a graphics+compute queue that supports presentation"
        : "Could not find a graphics+compute queue"
    );
  }

  float queue_priority = 0.5f;
  auto device_queue_create_info = vk::DeviceQueueCreateInfo()
                                    .setQueueFamilyIndex(this->queue_index)
                                    .setQueueCount(1)
                                    .setPQueuePriorities(&queue_priority);

  VK_ASSIGN_OR_RETURN(
    auto available_extensions,
    this->physical_device.enumerateDeviceExtensionProperties()
  );
  bool fault_ext_available = std::ranges::any_of(available_extensions, [](auto const& e) {
    return strcmp(e.extensionName, VK_EXT_DEVICE_FAULT_EXTENSION_NAME) == 0;
  });
  this->device_fault_enabled = false;
  if (fault_ext_available) {
    // Query fault features only when the extension exists.
    auto fault_support =
      this->physical_device
        .getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceFaultFeaturesEXT>();
    this->device_fault_enabled =
      fault_support.get<vk::PhysicalDeviceFaultFeaturesEXT>().deviceFault == vk::True;
  }

  auto has_extension = [&available_extensions](const char* name) {
    return std::ranges::any_of(available_extensions, [name](auto const& ext) {
      return strcmp(ext.extensionName, name) == 0;
    });
  };
  this->ray_query_enabled = false;
  bool ray_query_extensions_available = has_extension(vk::KHRAccelerationStructureExtensionName)
    && has_extension(vk::KHRDeferredHostOperationsExtensionName)
    && has_extension(vk::KHRRayQueryExtensionName);
  if (ray_query_extensions_available) {
    auto ray_query_support = this->physical_device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
      vk::PhysicalDeviceRayQueryFeaturesKHR>();
    const bool queue_supports_compute =
      !!(queue_family_properties[this->queue_index].queueFlags & vk::QueueFlagBits::eCompute);
    this->ray_query_enabled = queue_supports_compute
      && ray_query_support.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>()
           .accelerationStructure
      && ray_query_support.get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery;
  }

  bool headless = !this->renderer_->has_surface();
  std::vector<const char*> enabled_extensions;
  for (auto ext : this->required_device_extension_) {
    if (skip_for_headless(ext, headless)) {
      continue;
    }
    enabled_extensions.push_back(ext);
  }
  if (this->device_fault_enabled) {
    enabled_extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
  }
  if (this->ray_query_enabled) {
    enabled_extensions.push_back(vk::KHRAccelerationStructureExtensionName);
    enabled_extensions.push_back(vk::KHRDeferredHostOperationsExtensionName);
    enabled_extensions.push_back(vk::KHRRayQueryExtensionName);
  }

  DeviceFeatures features;
  features.acceleration_structure.setAccelerationStructure(this->ray_query_enabled);
  features.ray_query.setRayQuery(this->ray_query_enabled);
  auto feature_chain = vk::StructureChain {
    features.features2,
    features.v14,
    features.v13,
    features.v12,
    features.v11,
    features.ext_dynamic,
    features.heap,
    features.untyped,
    features.acceleration_structure,
    features.ray_query,
    features.fault,
  };
  if (!this->ray_query_enabled) {
    feature_chain.unlink<vk::PhysicalDeviceRayQueryFeaturesKHR>();
    feature_chain.unlink<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
  }
  if (!this->device_fault_enabled) {
    feature_chain.unlink<vk::PhysicalDeviceFaultFeaturesEXT>();
  }
  auto device_create_info =
    vk::DeviceCreateInfo()
      .setPQueueCreateInfos(&device_queue_create_info)
      .setQueueCreateInfoCount(1)
      .setEnabledExtensionCount(static_cast<uint32_t>(enabled_extensions.size()))
      .setPpEnabledExtensionNames(enabled_extensions.data());
  device_create_info.setPNext(&feature_chain.get<vk::PhysicalDeviceFeatures2>());

  VK_ASSIGN_OR_RETURN(this->device, this->physical_device.createDevice(device_create_info));

  this->queue = this->device.getQueue(this->queue_index, 0);

  return hierro::Ok();
}

void Device::set_name(vk::ObjectType type, uint64_t handle, std::string_view name) const {
  if (!this->renderer_->instance->debug_utils_enabled || handle == 0) {
    return;
  }
  std::string owned(name);
  auto info =
    vk::DebugUtilsObjectNameInfoEXT().setObjectType(type).setObjectHandle(handle).setPObjectName(
      owned.c_str()
    );
  this->device.setDebugUtilsObjectNameEXT(info);
}

hierro::StatusOr<bool> Device::is_device_suitable(vk::raii::PhysicalDevice& device) {
  bool supportsVulkan1_4 = device.getProperties().apiVersion >= VK_API_VERSION_1_4;

  auto queue_families = device.getQueueFamilyProperties();
  const bool headless = !this->renderer_->has_surface();
  bool supports_queue = false;
  const auto required_queues =
    vk::QueueFlags(vk::QueueFlagBits::eGraphics) | vk::QueueFlagBits::eCompute;
  for (uint32_t index = 0; index < queue_families.size(); ++index) {
    if ((queue_families[index].queueFlags & required_queues) != required_queues) {
      continue;
    }
    if (headless) {
      supports_queue = true;
      break;
    }
    VK_ASSIGN_OR_RETURN(
      auto presents,
      device.getSurfaceSupportKHR(index, this->renderer_->surface)
    );
    if (presents) {
      supports_queue = true;
      break;
    }
  }

  VK_ASSIGN_OR_RETURN(
    auto available_device_extensions,
    device.enumerateDeviceExtensionProperties()
  );
  // Must mirror create_logical_device().
  auto supports_all_required_extensions = std::ranges::all_of(
    this->required_device_extension_,
    [&available_device_extensions, headless](auto const& required_device_extension) {
      if (skip_for_headless(required_device_extension, headless)) {
        return true;
      }
      return std::ranges::any_of(
        available_device_extensions,
        [required_device_extension](auto const& available_device_extension) {
          return strcmp(available_device_extension.extensionName, required_device_extension) == 0;
        }
      );
    }
  );

  // Must mirror create_logical_device() (except opportunistic deviceFault).
  auto features = device.template getFeatures2<
    vk::PhysicalDeviceFeatures2,
    vk::PhysicalDeviceVulkan14Features,
    vk::PhysicalDeviceVulkan13Features,
    vk::PhysicalDeviceVulkan12Features,
    vk::PhysicalDeviceVulkan11Features,
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
    vk::PhysicalDeviceDescriptorHeapFeaturesEXT,
    vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>();
  bool supports_required_features =
    features.template get<vk::PhysicalDeviceFeatures2>().features.samplerAnisotropy
    && features.template get<vk::PhysicalDeviceFeatures2>().features.sampleRateShading
    && features.template get<vk::PhysicalDeviceVulkan14Features>().maintenance5
    && features.template get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering
    && features.template get<vk::PhysicalDeviceVulkan13Features>().synchronization2
    && features.template get<vk::PhysicalDeviceVulkan12Features>().runtimeDescriptorArray
    && features.template get<vk::PhysicalDeviceVulkan12Features>().bufferDeviceAddress
    && features.template get<vk::PhysicalDeviceVulkan11Features>().shaderDrawParameters
    && features.template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>()
         .extendedDynamicState
    && features.template get<vk::PhysicalDeviceDescriptorHeapFeaturesEXT>().descriptorHeap
    && features.template get<vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>()
         .shaderUntypedPointers;

  return supportsVulkan1_4 && supports_queue && supports_all_required_extensions
    && supports_required_features;
}

} // namespace hierro
