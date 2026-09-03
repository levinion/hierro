#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include "hierro/renderer/device.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Device>> Device::init(Renderer* renderer) {
  auto device = std::make_unique<Device>(renderer);
  RETURN_IF_ERROR(device->pick_physical_device());
  RETURN_IF_ERROR(device->create_logical_device());
  return device;
}

absl::Status Device::pick_physical_device() {
  VK_ASSIGN_OR_RETURN(
    auto physical_devices,
    this->renderer->instance->instance.enumeratePhysicalDevices()
  );
  if (physical_devices.empty()) {
    return absl::InternalError("failed to find GPUs with Vulkan support!");
  }
  for (auto& device : physical_devices) {
    ASSIGN_OR_RETURN(auto suitable, is_device_suitable(device));
    if (suitable) {
      this->physical_device = device;
      this->msaa_samples = this->get_max_usable_sample_count();
      return absl::OkStatus();
    }
  }
  return absl::InternalError("failed to find a suitable GPU!");
}

absl::Status Device::create_logical_device() {
  std::vector<vk::QueueFamilyProperties> queue_family_properties =
    this->physical_device.getQueueFamilyProperties();

  for (uint32_t qfp_index = 0; qfp_index < queue_family_properties.size();
       qfp_index++) {
    if (
      (queue_family_properties[qfp_index].queueFlags
       & vk::QueueFlagBits::eGraphics)
    ) {
      VK_ASSIGN_OR_RETURN(
        auto is_surface_supported,
        this->physical_device
          .getSurfaceSupportKHR(qfp_index, this->renderer->surface)
      );
      if (is_surface_supported) {
        this->queue_index = qfp_index;
        break;
      }
    }
  }
  if (this->queue_index == static_cast<uint32_t>(~0)) {
    return absl::InternalError(
      "Could not find a queue for graphics and present -> terminating"
    );
  }

  float queue_priority = 0.5f;
  auto device_queue_create_info = vk::DeviceQueueCreateInfo()
                                    .setQueueFamilyIndex(this->queue_index)
                                    .setQueueCount(1)
                                    .setPQueuePriorities(&queue_priority);

  vk::PhysicalDeviceFaultFeaturesEXT faultFeatures;
  faultFeatures.setDeviceFault(vk::True);
  auto feature_chain = vk::StructureChain {
    vk::PhysicalDeviceFeatures2().setFeatures(
      vk::PhysicalDeviceFeatures()
        .setSamplerAnisotropy(vk::True)
        .setSampleRateShading(vk::True)
    ),

    vk::PhysicalDeviceVulkan14Features().setMaintenance5(vk::True),
    vk::PhysicalDeviceVulkan13Features()
      .setDynamicRendering(vk::True)
      .setSynchronization2(vk::True),
    vk::PhysicalDeviceVulkan12Features()
      .setRuntimeDescriptorArray(vk::True)
      .setBufferDeviceAddress(vk::True),
    vk::PhysicalDeviceVulkan11Features().setShaderDrawParameters(vk::True),
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT().setExtendedDynamicState(
      vk::True
    ),
    vk::PhysicalDeviceUnifiedImageLayoutsFeaturesKHR().setUnifiedImageLayouts(
      vk::True
    ),
    vk::PhysicalDeviceDescriptorHeapFeaturesEXT().setDescriptorHeap(vk::True),
    vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR()
      .setShaderUntypedPointers(vk::True),
    faultFeatures
  };

  auto device_create_info =
    vk::DeviceCreateInfo()
      .setPQueueCreateInfos(&device_queue_create_info)
      .setQueueCreateInfoCount(1)
      .setEnabledExtensionCount(
        static_cast<uint32_t>(this->required_device_extension.size())
      )
      .setPpEnabledExtensionNames(this->required_device_extension.data())
      .setPNext(&feature_chain.get<vk::PhysicalDeviceFeatures2>());

  VK_ASSIGN_OR_RETURN(
    this->device,
    this->physical_device.createDevice(device_create_info)
  );

  this->queue = this->device.getQueue(this->queue_index, 0);

  return absl::OkStatus();
}

absl::StatusOr<bool>
Device::is_device_suitable(vk::raii::PhysicalDevice& device) {
  bool supportsVulkan1_4 =
    device.getProperties().apiVersion >= VK_API_VERSION_1_4;

  auto queue_families = device.getQueueFamilyProperties();
  auto supports_graphics =
    std::ranges::any_of(queue_families, [](auto const& qfp) {
      return !!(qfp.queueFlags & vk::QueueFlagBits::eGraphics);
    });

  VK_ASSIGN_OR_RETURN(
    auto available_device_extensions,
    device.enumerateDeviceExtensionProperties()
  );
  auto supports_all_required_extensions = std::ranges::all_of(
    this->required_device_extension,
    [&available_device_extensions](auto const& required_device_extension) {
      return std::ranges::any_of(
        available_device_extensions,
        [required_device_extension](auto const& available_device_extension) {
          return strcmp(
                   available_device_extension.extensionName,
                   required_device_extension
                 )
            == 0;
        }
      );
    }
  );

  // must mirror every feature enabled in create_logical_device()
  auto features = device.template getFeatures2<
    vk::PhysicalDeviceFeatures2,
    vk::PhysicalDeviceVulkan14Features,
    vk::PhysicalDeviceVulkan13Features,
    vk::PhysicalDeviceVulkan12Features,
    vk::PhysicalDeviceVulkan11Features,
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
    vk::PhysicalDeviceDescriptorHeapFeaturesEXT,
    vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR,
    vk::PhysicalDeviceUnifiedImageLayoutsFeaturesKHR>();
  bool supports_required_features =
    features.template get<vk::PhysicalDeviceFeatures2>()
      .features.samplerAnisotropy
    && features.template get<vk::PhysicalDeviceFeatures2>()
      .features.sampleRateShading
    && features.template get<vk::PhysicalDeviceVulkan14Features>()
         .maintenance5
    && features.template get<vk::PhysicalDeviceVulkan13Features>()
         .dynamicRendering
    && features.template get<vk::PhysicalDeviceVulkan13Features>()
         .synchronization2
    && features.template get<vk::PhysicalDeviceVulkan12Features>()
         .runtimeDescriptorArray
    && features.template get<vk::PhysicalDeviceVulkan12Features>()
         .bufferDeviceAddress
    && features.template get<vk::PhysicalDeviceVulkan11Features>()
         .shaderDrawParameters
    && features
         .template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>()
         .extendedDynamicState
    && features.template get<vk::PhysicalDeviceDescriptorHeapFeaturesEXT>()
         .descriptorHeap
    && features
         .template get<vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>()
         .shaderUntypedPointers
    && features.template get<vk::PhysicalDeviceUnifiedImageLayoutsFeaturesKHR>()
         .unifiedImageLayouts;

  return supportsVulkan1_4 && supports_graphics
    && supports_all_required_extensions && supports_required_features;
}

absl::StatusOr<uint32_t> Device::find_memory_type(
  uint32_t type_filter,
  vk::MemoryPropertyFlags properties
) {
  auto mem_properties = this->physical_device.getMemoryProperties();
  for (size_t i = 0; i < mem_properties.memoryTypeCount; i++) {
    if (
      (type_filter & (1 << i))
      && (mem_properties.memoryTypes[i].propertyFlags & properties)
        == properties
    ) {
      return i;
    }
  }

  return absl::InternalError("failed to find suitable memory type!");
}

vk::SampleCountFlagBits Device::get_max_usable_sample_count() {
  vk::PhysicalDeviceProperties physical_device_properties =
    this->physical_device.getProperties();

  vk::SampleCountFlags counts =
    physical_device_properties.limits.framebufferColorSampleCounts
    & physical_device_properties.limits.framebufferDepthSampleCounts;
  if (counts & vk::SampleCountFlagBits::e64) {
    return vk::SampleCountFlagBits::e64;
  }
  if (counts & vk::SampleCountFlagBits::e32) {
    return vk::SampleCountFlagBits::e32;
  }
  if (counts & vk::SampleCountFlagBits::e16) {
    return vk::SampleCountFlagBits::e16;
  }
  if (counts & vk::SampleCountFlagBits::e8) {
    return vk::SampleCountFlagBits::e8;
  }
  if (counts & vk::SampleCountFlagBits::e4) {
    return vk::SampleCountFlagBits::e4;
  }
  if (counts & vk::SampleCountFlagBits::e2) {
    return vk::SampleCountFlagBits::e2;
  }

  return vk::SampleCountFlagBits::e1;
}

} // namespace hierro
