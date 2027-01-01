#include "hierro/render/vulkan/device/instance.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/vulkan/device/device.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

// Everything probed once per physical device. pick_physical_device() fills
// this in, create_logical_device() consumes it, so the two decisions cannot
// drift apart.
struct DeviceSupport {
  vk::PhysicalDeviceProperties properties;
  std::vector<std::string> extensions;

  uint32_t api_version = 0;
  uint32_t queue_family = ~0u;

  bool device_fault = false;
  bool ray_query = false;
  bool heap = false;
  bool bindless = false;

  bool sampler_anisotropy = false;
  bool sample_rate_shading = false;
  bool fill_mode_non_solid = false;
  bool dynamic_rendering = false;
  bool synchronization2 = false;
  bool shader_demote_to_helper_invocation = false;
  bool buffer_device_address = false;
  bool timeline_semaphore = false;
  bool shader_draw_parameters = false;
  bool multi_draw_indirect = false;
  bool draw_indirect_first_instance = false;
  bool draw_indirect_count = false;
  bool extended_dynamic_state = false;
  bool runtime_descriptor_array = false;

  bool maintenance5 = false;
  bool descriptor_heap_feature = false;
  bool shader_untyped_pointers_feature = false;
  bool acceleration_structure_feature = false;
  bool acceleration_structure_update_after_bind = false;
  bool ray_query_feature = false;
  bool device_fault_feature = false;

  bool descriptor_binding_sampled_image_update_after_bind = false;
  bool descriptor_binding_storage_image_update_after_bind = false;
  bool descriptor_binding_partially_bound = false;
  bool shader_sampled_image_array_non_uniform_indexing = false;
  bool shader_storage_image_array_non_uniform_indexing = false;

  bool portability_subset_extension = false;
  bool device_fault_extension = false;
  bool acceleration_structure_extension = false;
  bool deferred_host_operations_extension = false;
  bool ray_query_extension = false;
  bool descriptor_heap_extension = false;
  bool shader_untyped_pointers_extension = false;
  bool extended_dynamic_state_extension = false;

  bool has_extension(std::string_view name) const {
    return std::ranges::find(this->extensions, std::string(name)) != this->extensions.end();
  }

  bool has_common_features() const {
    return this->api_version >= VK_API_VERSION_1_3 && this->queue_family != ~0u
      && this->sampler_anisotropy && this->sample_rate_shading && this->dynamic_rendering
      && this->synchronization2 && this->buffer_device_address && this->shader_draw_parameters
      && this->extended_dynamic_state && this->runtime_descriptor_array;
  }
};

namespace {
  // Headless devices need no swapchain extension.
  bool skip_for_headless(std::string_view ext, bool headless) {
    return headless && ext == vk::KHRSwapchainExtensionName;
  }

  int device_type_rank(vk::PhysicalDeviceType type) {
    switch (type) {
      case vk::PhysicalDeviceType::eDiscreteGpu:
        return 4;
      case vk::PhysicalDeviceType::eIntegratedGpu:
        return 3;
      case vk::PhysicalDeviceType::eVirtualGpu:
        return 2;
      case vk::PhysicalDeviceType::eCpu:
        return 1;
      default:
        return 0;
    }
  }

  const char* binding_model_name(BindingModel model) {
    return model == BindingModel::eDescriptorHeap ? "descriptor_heap" : "bindless_set";
  }

  struct SelectedDevice {
    DeviceSupport support;
    BindingModel model = BindingModel::eBindlessSet;
    int score = 0;
  };
  uint32_t find_graphics_compute_queue(
    vk::raii::PhysicalDevice& device,
    bool headless,
    VkSurfaceKHR surface
  ) {
    auto queue_families = device.getQueueFamilyProperties();
    const auto required_queues =
      vk::QueueFlagBits(vk::QueueFlagBits::eGraphics) | vk::QueueFlagBits::eCompute;
    for (uint32_t index = 0; index < queue_families.size(); ++index) {
      if ((queue_families[index].queueFlags & required_queues) != required_queues) {
        continue;
      }
      if (headless) {
        return index;
      }
      auto presents = device.getSurfaceSupportKHR(index, surface);
      if (presents.result == vk::Result::eSuccess && presents.value) {
        return index;
      }
    }
    return ~0u;
  }

  void probe_device_features(vk::raii::PhysicalDevice& device, DeviceSupport& support) {
    // Feature queries that are core in 1.3+ are only valid on such devices.
    if (support.api_version < VK_API_VERSION_1_3) {
      return;
    }

    auto base = device.getFeatures2<
      vk::PhysicalDeviceFeatures2,
      vk::PhysicalDeviceVulkan13Features,
      vk::PhysicalDeviceVulkan12Features,
      vk::PhysicalDeviceVulkan11Features>();
    const auto& features2 = base.get<vk::PhysicalDeviceFeatures2>();
    const auto& v13 = base.get<vk::PhysicalDeviceVulkan13Features>();
    const auto& v12 = base.get<vk::PhysicalDeviceVulkan12Features>();
    const auto& v11 = base.get<vk::PhysicalDeviceVulkan11Features>();
    support.sampler_anisotropy = features2.features.samplerAnisotropy == vk::True;
    support.sample_rate_shading = features2.features.sampleRateShading == vk::True;
    support.fill_mode_non_solid = features2.features.fillModeNonSolid == vk::True;
    support.dynamic_rendering = v13.dynamicRendering == vk::True;
    support.synchronization2 = v13.synchronization2 == vk::True;
    support.shader_demote_to_helper_invocation = v13.shaderDemoteToHelperInvocation == vk::True;
    support.buffer_device_address = v12.bufferDeviceAddress == vk::True;
    support.timeline_semaphore = v12.timelineSemaphore == vk::True;
    support.runtime_descriptor_array = v12.runtimeDescriptorArray == vk::True;
    support.shader_draw_parameters = v11.shaderDrawParameters == vk::True;
    support.multi_draw_indirect = features2.features.multiDrawIndirect == vk::True;
    support.draw_indirect_first_instance = features2.features.drawIndirectFirstInstance == vk::True;
    support.draw_indirect_count = v12.drawIndirectCount == vk::True;
    support.descriptor_binding_sampled_image_update_after_bind =
      v12.descriptorBindingSampledImageUpdateAfterBind == vk::True;
    support.descriptor_binding_storage_image_update_after_bind =
      v12.descriptorBindingStorageImageUpdateAfterBind == vk::True;
    support.descriptor_binding_partially_bound = v12.descriptorBindingPartiallyBound == vk::True;
    support.shader_sampled_image_array_non_uniform_indexing =
      v12.shaderSampledImageArrayNonUniformIndexing == vk::True;
    support.shader_storage_image_array_non_uniform_indexing =
      v12.shaderStorageImageArrayNonUniformIndexing == vk::True;

    if (support.extended_dynamic_state_extension) {
      auto extended = device.getFeatures2<
        vk::PhysicalDeviceFeatures2,
        vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
      support.extended_dynamic_state =
        extended.get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>().extendedDynamicState
        == vk::True;
    }

    if (support.api_version >= VK_API_VERSION_1_4) {
      auto v14 =
        device.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan14Features>();
      support.maintenance5 = v14.get<vk::PhysicalDeviceVulkan14Features>().maintenance5 == vk::True;
    }

    if (support.descriptor_heap_extension) {
      auto heap =
        device
          .getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceDescriptorHeapFeaturesEXT>();
      support.descriptor_heap_feature =
        heap.get<vk::PhysicalDeviceDescriptorHeapFeaturesEXT>().descriptorHeap == vk::True;
    }
    if (support.shader_untyped_pointers_extension) {
      auto untyped = device.getFeatures2<
        vk::PhysicalDeviceFeatures2,
        vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>();
      support.shader_untyped_pointers_feature =
        untyped.get<vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>().shaderUntypedPointers
        == vk::True;
    }
    if (support.acceleration_structure_extension) {
      auto accel = device.getFeatures2<
        vk::PhysicalDeviceFeatures2,
        vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
      const auto& acceleration = accel.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
      support.acceleration_structure_feature = acceleration.accelerationStructure == vk::True;
      support.acceleration_structure_update_after_bind =
        acceleration.descriptorBindingAccelerationStructureUpdateAfterBind == vk::True;
    }
    if (support.ray_query_extension) {
      auto ray_query =
        device.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceRayQueryFeaturesKHR>();
      support.ray_query_feature =
        ray_query.get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery == vk::True;
    }
    if (support.device_fault_extension) {
      auto fault =
        device.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceFaultFeaturesEXT>();
      support.device_fault_feature =
        fault.get<vk::PhysicalDeviceFaultFeaturesEXT>().deviceFault == vk::True;
    }

    const bool common = support.has_common_features();
    support.heap = common && support.api_version >= VK_API_VERSION_1_4 && support.maintenance5
      && support.descriptor_heap_extension && support.shader_untyped_pointers_extension
      && support.descriptor_heap_feature && support.shader_untyped_pointers_feature;
    support.bindless = common && support.runtime_descriptor_array
      && support.descriptor_binding_sampled_image_update_after_bind
      && support.descriptor_binding_storage_image_update_after_bind
      && support.descriptor_binding_partially_bound
      && support.shader_sampled_image_array_non_uniform_indexing
      && support.shader_storage_image_array_non_uniform_indexing;
    support.ray_query = common && support.acceleration_structure_extension
      && support.deferred_host_operations_extension && support.ray_query_extension
      && support.acceleration_structure_feature && support.ray_query_feature;
    support.device_fault = support.device_fault_extension && support.device_fault_feature;
  }

  enum class RequestedModel { eAuto, eHeap, eBindless };

  hierro::StatusOr<RequestedModel> parse_requested_binding_model() {
    RequestedModel requested = RequestedModel::eAuto;
    if (const char* env = std::getenv("HIERRO_BINDING_MODEL"); env != nullptr && *env != '\0') {
      const std::string_view value(env);
      if (value == "heap") {
        requested = RequestedModel::eHeap;
      } else if (value == "bindless") {
        requested = RequestedModel::eBindless;
      } else {
        return hierro::InvalidArgument(
          "HIERRO_BINDING_MODEL must be 'heap' or 'bindless', got '" + std::string(value) + "'"
        );
      }
    }
    return requested;
  }

  std::optional<BindingModel> select_binding_model(
    const DeviceSupport& support,
    RequestedModel requested
  ) {
    if (requested == RequestedModel::eHeap) {
      if (support.heap) {
        return BindingModel::eDescriptorHeap;
      }
    } else if (requested == RequestedModel::eBindless) {
      if (support.bindless) {
        return BindingModel::eBindlessSet;
      }
    } else if (support.heap) {
      return BindingModel::eDescriptorHeap;
    } else if (support.bindless) {
      return BindingModel::eBindlessSet;
    }
    return std::nullopt;
  }

  hierro::Status no_suitable_device_error(
    const DeviceInitOptions& options,
    RequestedModel requested
  ) {
    if (options.physical_device_selector || !options.extra_device_extensions.empty()) {
      return hierro::NotFound(
        "no physical device matched the requested selector or required device extensions"
      );
    }
    if (requested == RequestedModel::eHeap) {
      return hierro::Unsupported(
        "HIERRO_BINDING_MODEL=heap but no device supports VK_EXT_descriptor_heap "
        "(requires Vulkan 1.4, VK_EXT_descriptor_heap and VK_KHR_shader_untyped_pointers)"
      );
    }
    if (requested == RequestedModel::eBindless) {
      return hierro::Unsupported(
        "HIERRO_BINDING_MODEL=bindless but no device supports the required "
        "Vulkan 1.3 descriptor-indexing features"
      );
    }
    return hierro::Unsupported(
      "failed to find a suitable GPU (requires Vulkan 1.3, a graphics+compute queue and "
      "descriptor binding support)"
    );
  }

  std::vector<const char*> collect_enabled_extensions(
    const DeviceSupport& support,
    std::span<const char* const> required,
    const std::vector<std::string>& extra,
    BindingModel model,
    bool headless,
    bool device_fault,
    bool ray_query
  ) {
    std::vector<const char*> enabled_extensions;
    for (auto extension : required) {
      if (skip_for_headless(extension, headless)) {
        continue;
      }
      enabled_extensions.push_back(extension);
    }
    if (support.portability_subset_extension) {
      enabled_extensions.push_back("VK_KHR_portability_subset");
    }
    if (support.extended_dynamic_state_extension) {
      enabled_extensions.push_back(vk::EXTExtendedDynamicStateExtensionName);
    }
    if (model == BindingModel::eDescriptorHeap) {
      enabled_extensions.push_back(vk::EXTDescriptorHeapExtensionName);
      enabled_extensions.push_back(vk::KHRShaderUntypedPointersExtensionName);
    }
    if (device_fault) {
      enabled_extensions.push_back(vk::EXTDeviceFaultExtensionName);
    }
    if (ray_query) {
      enabled_extensions.push_back(vk::KHRAccelerationStructureExtensionName);
      enabled_extensions.push_back(vk::KHRDeferredHostOperationsExtensionName);
      enabled_extensions.push_back(vk::KHRRayQueryExtensionName);
    }
    for (const auto& extension : extra) {
      if (
        std::ranges::find_if(enabled_extensions, [&](const char* enabled) {
          return extension == enabled;
        }) == enabled_extensions.end()
      ) {
        enabled_extensions.push_back(extension.c_str());
      }
    }
    return enabled_extensions;
  }

  using DeviceFeatureChain = vk::StructureChain<
    vk::PhysicalDeviceFeatures2,
    vk::PhysicalDeviceVulkan14Features,
    vk::PhysicalDeviceVulkan13Features,
    vk::PhysicalDeviceVulkan12Features,
    vk::PhysicalDeviceVulkan11Features,
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT,
    vk::PhysicalDeviceDescriptorHeapFeaturesEXT,
    vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR,
    vk::PhysicalDeviceAccelerationStructureFeaturesKHR,
    vk::PhysicalDeviceRayQueryFeaturesKHR,
    vk::PhysicalDeviceFaultFeaturesEXT>;

  DeviceFeatureChain build_device_feature_chain(
    const DeviceSupport& support,
    BindingModel model,
    bool ray_query_enabled,
    bool acceleration_structure_update_after_bind,
    bool device_fault_enabled
  ) {
    auto base_features =
      vk::PhysicalDeviceFeatures().setSamplerAnisotropy(vk::True).setSampleRateShading(vk::True);
    if (support.fill_mode_non_solid) {
      base_features.setFillModeNonSolid(vk::True);
    }
    if (support.multi_draw_indirect) {
      base_features.setMultiDrawIndirect(vk::True);
    }
    if (support.draw_indirect_first_instance) {
      base_features.setDrawIndirectFirstInstance(vk::True);
    }
    auto features2 = vk::PhysicalDeviceFeatures2().setFeatures(base_features);
    auto v14 = vk::PhysicalDeviceVulkan14Features().setMaintenance5(vk::True);
    auto v13 = vk::PhysicalDeviceVulkan13Features().setDynamicRendering(vk::True).setSynchronization2(
      vk::True
    );
    if (support.shader_demote_to_helper_invocation) {
      v13.setShaderDemoteToHelperInvocation(vk::True);
    }
    auto v12 = vk::PhysicalDeviceVulkan12Features()
                 .setRuntimeDescriptorArray(vk::True)
                 .setBufferDeviceAddress(vk::True)
                 .setTimelineSemaphore(support.timeline_semaphore)
                 .setDrawIndirectCount(support.draw_indirect_count);
    auto v11 = vk::PhysicalDeviceVulkan11Features().setShaderDrawParameters(vk::True);
    auto ext_dynamic =
      vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT().setExtendedDynamicState(vk::True);
    auto heap = vk::PhysicalDeviceDescriptorHeapFeaturesEXT().setDescriptorHeap(vk::True);
    auto untyped =
      vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR().setShaderUntypedPointers(vk::True);
    auto acceleration_structure =
      vk::PhysicalDeviceAccelerationStructureFeaturesKHR()
        .setAccelerationStructure(ray_query_enabled)
        .setDescriptorBindingAccelerationStructureUpdateAfterBind(
          ray_query_enabled && acceleration_structure_update_after_bind
        );
    auto ray_query = vk::PhysicalDeviceRayQueryFeaturesKHR().setRayQuery(ray_query_enabled);
    auto fault = vk::PhysicalDeviceFaultFeaturesEXT().setDeviceFault(device_fault_enabled);

    if (model == BindingModel::eBindlessSet) {
      v12.setDescriptorBindingSampledImageUpdateAfterBind(vk::True)
        .setDescriptorBindingStorageImageUpdateAfterBind(vk::True)
        .setDescriptorBindingPartiallyBound(vk::True)
        .setShaderSampledImageArrayNonUniformIndexing(vk::True)
        .setShaderStorageImageArrayNonUniformIndexing(vk::True);
    }

    DeviceFeatureChain feature_chain {
      features2,
      v14,
      v13,
      v12,
      v11,
      ext_dynamic,
      heap,
      untyped,
      acceleration_structure,
      ray_query,
      fault,
    };
    if (model != BindingModel::eDescriptorHeap) {
      // Bindless set mode must not advertise descriptor-heap/v14 features.
      feature_chain.unlink<vk::PhysicalDeviceVulkan14Features>();
      feature_chain.unlink<vk::PhysicalDeviceDescriptorHeapFeaturesEXT>();
      feature_chain.unlink<vk::PhysicalDeviceShaderUntypedPointersFeaturesKHR>();
    }
    if (!support.extended_dynamic_state_extension) {
      feature_chain.unlink<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
    }
    if (!ray_query_enabled) {
      feature_chain.unlink<vk::PhysicalDeviceRayQueryFeaturesKHR>();
      feature_chain.unlink<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>();
    }
    if (!device_fault_enabled) {
      feature_chain.unlink<vk::PhysicalDeviceFaultFeaturesEXT>();
    }
    return feature_chain;
  }
} // namespace

// Probes one physical device for both binding models. Queue selection and
// every optional extension/feature are recorded here.
hierro::StatusOr<DeviceSupport>
query_device_support(vk::raii::PhysicalDevice& device, bool headless, VkSurfaceKHR surface) {
  DeviceSupport support;
  support.properties = device.getProperties();
  support.api_version = support.properties.apiVersion;

  VK_ASSIGN_OR_RETURN(auto extensions, device.enumerateDeviceExtensionProperties());
  support.extensions.reserve(extensions.size());
  for (auto const& extension : extensions) {
    support.extensions.emplace_back(extension.extensionName);
  }

  support.portability_subset_extension =
    support.has_extension("VK_KHR_portability_subset");
  support.device_fault_extension = support.has_extension(vk::EXTDeviceFaultExtensionName);
  support.acceleration_structure_extension =
    support.has_extension(vk::KHRAccelerationStructureExtensionName);
  support.deferred_host_operations_extension =
    support.has_extension(vk::KHRDeferredHostOperationsExtensionName);
  support.ray_query_extension = support.has_extension(vk::KHRRayQueryExtensionName);
  support.descriptor_heap_extension = support.has_extension(vk::EXTDescriptorHeapExtensionName);
  support.shader_untyped_pointers_extension =
    support.has_extension(vk::KHRShaderUntypedPointersExtensionName);
  support.extended_dynamic_state_extension =
    support.has_extension(vk::EXTExtendedDynamicStateExtensionName);

  support.queue_family = find_graphics_compute_queue(device, headless, surface);
  probe_device_features(device, support);
  return support;
}

Device::Device(Instance& instance, VkSurfaceKHR surface, DeviceInitOptions options) :
  instance_(&instance),
  surface_(surface),
  options_(std::move(options)) {}

hierro::StatusOr<std::unique_ptr<Device>> Device::init(Instance& instance, VkSurfaceKHR surface) {
  return Device::init(instance, surface, DeviceInitOptions {});
}

hierro::StatusOr<std::unique_ptr<Device>>
Device::init(Instance& instance, VkSurfaceKHR surface, DeviceInitOptions options) {
  auto device = std::make_unique<Device>(instance, surface, std::move(options));
  HIERRO_RETURN_IF_ERROR(device->pick_physical_device());
  HIERRO_RETURN_IF_ERROR(device->create_logical_device());
  return device;
}

hierro::StatusOr<std::unique_ptr<Device>>
Device::init_with_surface_provider(Instance& instance, const SurfaceProvider& provider) {
  auto device = std::make_unique<Device>(instance, VK_NULL_HANDLE);
  HIERRO_RETURN_IF_ERROR(device->pick_physical_device());

  uint64_t raw_surface = 0;
  const auto instance_handle = static_cast<VkInstance>(*instance.instance);
  const auto physical_handle = static_cast<VkPhysicalDevice>(*device->physical_device);
  HIERRO_RETURN_IF_ERROR(provider.create_vulkan_surface_for_device(
    reinterpret_cast<void*>(instance_handle),
    reinterpret_cast<void*>(physical_handle),
    &raw_surface
  ));
  if (raw_surface == 0) {
    return hierro::InvalidArgument("surface provider returned a null VkSurfaceKHR");
  }
  device->surface_ = reinterpret_cast<VkSurfaceKHR>(raw_surface);
  auto present_support =
    device->physical_device.getSurfaceSupportKHR(device->queue_index, device->surface_);
  if (present_support.result != vk::Result::eSuccess || !present_support.value) {
    return hierro::Unsupported(
      "the selected physical device/queue cannot present to the host-provided surface"
    );
  }
  HIERRO_RETURN_IF_ERROR(device->create_logical_device());
  return device;
}

Device::~Device() = default;

hierro::Status Device::pick_physical_device() {
  VK_ASSIGN_OR_RETURN(auto physical_devices, this->instance_->instance.enumeratePhysicalDevices());
  if (physical_devices.empty()) {
    return hierro::Unsupported("failed to find GPUs with Vulkan support!");
  }

  HIERRO_ASSIGN_OR_RETURN(RequestedModel requested, parse_requested_binding_model());

  const bool headless = this->surface_ == VK_NULL_HANDLE;
  std::optional<SelectedDevice> selected;
  for (auto& physical_device : physical_devices) {
    if (
      this->options_.physical_device_selector
      && !this->options_.physical_device_selector(*physical_device)
    ) {
      continue;
    }
    HIERRO_ASSIGN_OR_RETURN(auto support, query_device_support(physical_device, headless, this->surface_));
    bool required_extension_missing = false;
    for (const auto& extension : this->options_.extra_device_extensions) {
      if (!support.has_extension(extension)) {
        required_extension_missing = true;
        break;
      }
    }
    if (required_extension_missing || !support.has_common_features()) {
      continue;
    }

    const auto model = select_binding_model(support, requested);
    if (!model) {
      continue;
    }

    const int score = device_type_rank(support.properties.deviceType) * 10
      + (support.ray_query ? 2 : 0) + (*model == BindingModel::eDescriptorHeap ? 1 : 0);
    if (!selected || score > selected->score) {
      selected = SelectedDevice { std::move(support), *model, score };
      this->physical_device = physical_device;
    }
  }

  if (!selected) {
    return no_suitable_device_error(this->options_, requested);
  }

  this->binding_model = selected->model;
  this->portability_subset_enabled = selected->support.portability_subset_extension;
  this->ray_query_enabled = selected->support.ray_query;
  this->acceleration_structure_update_after_bind =
    selected->support.acceleration_structure_update_after_bind;
  this->device_fault_enabled = selected->support.device_fault;
  this->timeline_semaphore_enabled = selected->support.timeline_semaphore;
  this->multi_draw_indirect_enabled = selected->support.multi_draw_indirect;
  this->draw_indirect_first_instance_enabled = selected->support.draw_indirect_first_instance;
  this->draw_indirect_count_enabled = selected->support.draw_indirect_count;
  this->support_ = std::make_unique<DeviceSupport>(std::move(selected->support));
  this->enabled_extra_extensions_.clear();
  const auto add_extra_extensions = [&](const std::vector<std::string>& requested_extensions) {
    for (const auto& extension : requested_extensions) {
      if (!this->support_->has_extension(extension)) {
        continue;
      }
      if (
        std::ranges::find(this->enabled_extra_extensions_, extension)
        == this->enabled_extra_extensions_.end()
      ) {
        this->enabled_extra_extensions_.push_back(extension);
      }
    }
  };
  add_extra_extensions(this->options_.extra_device_extensions);
  add_extra_extensions(this->options_.optional_device_extensions);

  hierro::log::info(
    "render",
    "GPU '{}' ({}) using binding model {}",
    this->support_->properties.deviceName.data(),
    vk::to_string(this->support_->properties.deviceType),
    binding_model_name(this->binding_model)
  );
  if (this->portability_subset_enabled) {
    hierro::log::debug("render", "VK_KHR_portability_subset will be enabled");
  }
  if (this->ray_query_enabled) {
    hierro::log::debug("render", "hardware ray query enabled");
  }
  return hierro::Ok();
}

hierro::Status Device::create_logical_device() {
  if (!this->support_) {
    return hierro::NotInitialized("create_logical_device: no probed device");
  }
  const DeviceSupport& support = *this->support_;
  this->queue_index = support.queue_family;
  this->fill_mode_non_solid_enabled = support.fill_mode_non_solid;

  float queue_priority = 0.5f;
  auto device_queue_create_info = vk::DeviceQueueCreateInfo()
                                    .setQueueFamilyIndex(this->queue_index)
                                    .setQueueCount(1)
                                    .setPQueuePriorities(&queue_priority);

  const bool headless = this->surface_ == VK_NULL_HANDLE;
  std::vector<const char*> enabled_extensions = collect_enabled_extensions(
    support,
    std::span<const char* const>(
      this->required_device_extension_.data(),
      this->required_device_extension_.size()
    ),
    this->enabled_extra_extensions_,
    this->binding_model,
    headless,
    this->device_fault_enabled,
    this->ray_query_enabled
  );
  auto feature_chain = build_device_feature_chain(
    support,
    this->binding_model,
    this->ray_query_enabled,
    this->acceleration_structure_update_after_bind,
    this->device_fault_enabled
  );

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

bool Device::has_extension(std::string_view name) const {
  return this->support_ && this->support_->has_extension(name);
}

void Device::set_name(vk::ObjectType type, uint64_t handle, std::string_view name) const {
  if (!this->instance_->debug_utils_enabled || handle == 0) {
    return;
  }
  std::string owned(name);
  auto info =
    vk::DebugUtilsObjectNameInfoEXT().setObjectType(type).setObjectHandle(handle).setPObjectName(
      owned.c_str()
    );
  this->device.setDebugUtilsObjectNameEXT(info);
}
} // namespace hierro
