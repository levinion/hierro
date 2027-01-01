#include "hierro/render/vulkan/device/instance.hpp"
#include "hierro/core/base/log.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/core/input/surface_provider.hpp"
#include <algorithm>
#include <cstring>

#if HIERRO_ENABLE_VALIDATION
constexpr bool enable_validation_layers = true;
#else
constexpr bool enable_validation_layers = false;
#endif

namespace {
// Forwards VK_EXT_debug_utils messages to hierro::log (and shows object names).
VKAPI_ATTR vk::Bool32 VKAPI_CALL debug_utils_callback(
  vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
  vk::DebugUtilsMessageTypeFlagsEXT /*type*/,
  const vk::DebugUtilsMessengerCallbackDataEXT* data,
  void* /*user_data*/
) {
  const char* id = (data && data->pMessageIdName) ? data->pMessageIdName : "unknown";
  const char* msg = (data && data->pMessage) ? data->pMessage : "";
  if (severity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
    hierro::log::error("render", "[validation] {}: {}", id, msg);
  } else if (severity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
    hierro::log::warn("render", "[validation] {}: {}", id, msg);
  } else {
    hierro::log::debug("render", "[validation] {}: {}", id, msg);
  }
  return vk::False;
}
} // namespace

namespace hierro {

hierro::StatusOr<std::unique_ptr<Instance>> Instance::init(
  const SurfaceProvider* provider,
  std::span<const std::string> extra_instance_extensions
) {
  auto instance = std::make_unique<Instance>();

  // App version is the lower of what the loader offers and the newest API
  // Hierro knows how to negotiate. 1.3 is the hard floor for both backends.
  uint32_t loader_version = VK_API_VERSION_1_0;
  const VkResult version_result = vkEnumerateInstanceVersion(&loader_version);
  if (version_result != VK_SUCCESS) {
    return hierro::Unsupported(
      "vkEnumerateInstanceVersion failed: " + std::to_string(static_cast<int>(version_result))
    );
  }
  const uint32_t api_version = std::min(loader_version, static_cast<uint32_t>(vk::ApiVersion14));
  if (api_version < VK_API_VERSION_1_3) {
    return hierro::Unsupported("Vulkan 1.3 or newer is required by the loader");
  }

  auto app_info = vk::ApplicationInfo()
                    .setPApplicationName("Hierro")
                    .setPEngineName("Hierro")
                    .setEngineVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setApiVersion(api_version);

  std::vector<char const*> layers;
  if (enable_validation_layers) {
    layers.push_back("VK_LAYER_KHRONOS_validation");
  }

  VK_ASSIGN_OR_RETURN(auto layer_properties, instance->context_.enumerateInstanceLayerProperties());
  auto unsupported_layer_it = std::ranges::find_if(layers, [&](auto& layer) {
    return std::ranges::none_of(layer_properties, [&](auto& layer_property) {
      return strcmp(layer_property.layerName, layer) == 0;
    });
  });
  if (unsupported_layer_it != layers.end()) {
    return hierro::Unsupported(
      "Required layer not supported: " + std::string(*unsupported_layer_it)
    );
  }

  std::vector<const char*> extensions;
  if (provider) {
    HIERRO_ASSIGN_OR_RETURN(extensions, provider->vulkan_instance_extensions());
  }
  for (const auto& extension : extra_instance_extensions) {
    const bool already_enabled = std::ranges::any_of(extensions, [&](const char* enabled) {
      return extension == enabled;
    });
    if (!already_enabled) {
      extensions.push_back(extension.c_str());
    }
  }
  VK_ASSIGN_OR_RETURN(
    auto extension_properties,
    instance->context_.enumerateInstanceExtensionProperties()
  );
  auto unsupported_property_it =
    std::ranges::find_if(extensions, [&extension_properties](auto const& extension) {
      return std::ranges::none_of(extension_properties, [&](auto const& extension_property) {
        return strcmp(extension_property.extensionName, extension) == 0;
      });
    });
  if (unsupported_property_it != extensions.end()) {
    return hierro::Unsupported(
      "Required extension not supported: " + std::string(*unsupported_property_it)
    );
  }

  // Optional: names resources in validation/RenderDoc output when available.
  if (enable_validation_layers) {
    bool has_debug_utils = std::ranges::any_of(extension_properties, [](auto const& property) {
      return strcmp(property.extensionName, vk::EXTDebugUtilsExtensionName) == 0;
    });
    if (has_debug_utils) {
      extensions.push_back(vk::EXTDebugUtilsExtensionName);
      instance->debug_utils_enabled = true;
    } else {
      hierro::log::warn("render", "VK_EXT_debug_utils not available; object names disabled");
    }
  }

  // Portability enumeration is required to see MoltenVK/portability-only
  // devices on macOS. Enable it whenever the loader advertises it.
  vk::InstanceCreateFlags instance_flags;
  bool has_portability_enumeration =
    std::ranges::any_of(extension_properties, [](auto const& property) {
      return strcmp(property.extensionName, vk::KHRPortabilityEnumerationExtensionName) == 0;
    });
  if (has_portability_enumeration) {
    const bool already_enabled = std::ranges::any_of(extensions, [](const char* extension) {
      return strcmp(extension, vk::KHRPortabilityEnumerationExtensionName) == 0;
    });
    if (!already_enabled) {
      extensions.push_back(vk::KHRPortabilityEnumerationExtensionName);
    }
    instance_flags |= vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR;
  }

  auto create_info = vk::InstanceCreateInfo()
                       .setFlags(instance_flags)
                       .setPApplicationInfo(&app_info)
                       .setEnabledExtensionCount(extensions.size())
                       .setPpEnabledExtensionNames(extensions.data())
                       .setEnabledLayerCount(layers.size())
                       .setPpEnabledLayerNames(layers.data());
  VK_ASSIGN_OR_RETURN(instance->instance, instance->context_.createInstance(create_info));

  if (instance->debug_utils_enabled) {
    hierro::log::debug(
      "render",
      "VK_EXT_debug_utils enabled; routing validation messages to hierro::log"
    );
    auto messenger_info = vk::DebugUtilsMessengerCreateInfoEXT()
                            .setMessageSeverity(
                              vk::DebugUtilsMessageSeverityFlagBitsEXT::eError
                              | vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning
                            )
                            .setMessageType(
                              vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral
                              | vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation
                              | vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance
                            )
                            .setPfnUserCallback(&debug_utils_callback);
    VK_ASSIGN_OR_RETURN(
      instance->debug_messenger,
      instance->instance.createDebugUtilsMessengerEXT(messenger_info)
    );
  }

  return instance;
}
} // namespace hierro
