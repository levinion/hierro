#include "hierro/renderer/instance.hpp"
#include "hierro/status.hpp"
#include "hierro/renderer/renderer.hpp"

#ifdef NDEBUG
constexpr bool enable_validation_layers = false;
#else
constexpr bool enable_validation_layers = true;
#endif

namespace hierro {

absl::StatusOr<std::unique_ptr<Instance>> Instance::init(Renderer* renderer) {
  auto instance = std::make_unique<Instance>(renderer);

  auto app_info = vk::ApplicationInfo()
                    .setPApplicationName("Hello Hierro")
                    .setApiVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setPEngineName("Hierro")
                    .setEngineVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setApiVersion(vk::ApiVersion14);

  std::vector<char const*> layers;
  if (enable_validation_layers) {
    const std::vector<char const*> validation_layers = {
      "VK_LAYER_KHRONOS_validation"
    };
    layers.assign(validation_layers.begin(), validation_layers.end());
  }

  // Check if the required layers are supported by the Vulkan implementation.
  VK_ASSIGN_OR_RETURN(
    auto layer_properties,
    instance->context.enumerateInstanceLayerProperties()
  );
  auto unsupported_layer_it = std::ranges::find_if(layers, [&](auto& layer) {
    return std::ranges::none_of(layer_properties, [&](auto& layer_property) {
      return strcmp(layer_property.layerName, layer) == 0;
    });
  });
  if (unsupported_layer_it != layers.end()) {
    return absl::InternalError(
      "Required layer not supported: " + std::string(*unsupported_layer_it)
    );
  }

  auto extensions = instance->renderer->window->get_extensions();
  // Check if the required extensions are supported by the Vulkan implementation.
  VK_ASSIGN_OR_RETURN(
    auto extension_properties,
    instance->context.enumerateInstanceExtensionProperties()
  );
  auto unsupported_property_it = std::ranges::find_if(
    extensions,
    [&extension_properties](auto const& extension) {
      return std::ranges::none_of(
        extension_properties,
        [&](auto const& extension_property) {
          return strcmp(extension_property.extensionName, extension) == 0;
        }
      );
    }
  );
  if (unsupported_property_it != extensions.end()) {
    return absl::InternalError(
      "Required extension not supported: "
      + std::string(*unsupported_property_it)
    );
  }

  auto create_info = vk::InstanceCreateInfo()
                       .setPApplicationInfo(&app_info)
                       .setEnabledExtensionCount(extensions.size())
                       .setPpEnabledExtensionNames(extensions.data())
                       .setEnabledLayerCount(layers.size())
                       .setPpEnabledLayerNames(layers.data());
  VK_ASSIGN_OR_RETURN(
    instance->instance,
    instance->context.createInstance(create_info)
  );

  return instance;
}
} // namespace hierro
