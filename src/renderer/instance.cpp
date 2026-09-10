#include "hierro/renderer/instance.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include "hierro/renderer/renderer.hpp"
#include <spdlog/spdlog.h>

#ifdef NDEBUG
constexpr bool enable_validation_layers = false;
#else
constexpr bool enable_validation_layers = true;
#endif

namespace {
// Forwards VK_EXT_debug_utils messages to spdlog (and shows object names).
VKAPI_ATTR vk::Bool32 VKAPI_CALL debug_utils_callback(
  vk::DebugUtilsMessageSeverityFlagBitsEXT severity,
  vk::DebugUtilsMessageTypeFlagsEXT /*type*/,
  const vk::DebugUtilsMessengerCallbackDataEXT* data,
  void* /*user_data*/
) {
  const char* id = (data && data->pMessageIdName) ? data->pMessageIdName : "unknown";
  const char* msg = (data && data->pMessage) ? data->pMessage : "";
  if (severity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eError) {
    spdlog::error("[validation] {}: {}", id, msg);
  } else if (severity & vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning) {
    spdlog::warn("[validation] {}: {}", id, msg);
  } else {
    spdlog::debug("[validation] {}: {}", id, msg);
  }
  return vk::False;
}
} // namespace

namespace hierro {

hierro::StatusOr<std::unique_ptr<Instance>> Instance::init(Renderer& renderer) {
  auto instance = std::make_unique<Instance>(renderer);

  auto app_info = vk::ApplicationInfo()
                    .setPApplicationName("Hierro")
                    .setPEngineName("Hierro")
                    .setEngineVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setApiVersion(vk::ApiVersion14);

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

  if (!instance->renderer_->canvas) {
    return hierro::NotInitialized("Instance::init: renderer canvas is null");
  }
  ASSIGN_OR_RETURN(auto extensions, instance->renderer_->canvas->instance_extensions());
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
      spdlog::warn("VK_EXT_debug_utils not available; object names disabled");
    }
  }

  auto create_info = vk::InstanceCreateInfo()
                       .setPApplicationInfo(&app_info)
                       .setEnabledExtensionCount(extensions.size())
                       .setPpEnabledExtensionNames(extensions.data())
                       .setEnabledLayerCount(layers.size())
                       .setPpEnabledLayerNames(layers.data());
  VK_ASSIGN_OR_RETURN(instance->instance, instance->context_.createInstance(create_info));

  if (instance->debug_utils_enabled) {
    spdlog::debug("VK_EXT_debug_utils enabled; routing validation messages to spdlog");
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
