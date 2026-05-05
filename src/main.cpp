#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_ASSERT_ON_RESULT

#include <absl/status/status.h>
#include <absl/status/statusor.h>
#include <absl/status/status_macros.h>
#include <absl/status/vk_status_macros.h>
#include <vulkan/vulkan_raii.hpp>
#include <GLFW/glfw3.h>
#include <print>
#include "hierro/fs.hpp"

constexpr int MAX_FRAMES_IN_FLIGHT = 2;

class Application {
public:
  absl::Status run();
  absl::Status init();
  bool framebuffer_resized = false;

private:
  absl::StatusOr<bool> is_device_suitable(vk::raii::PhysicalDevice& device);
  absl::Status init_vulkan();
  absl::Status init_surface();
  void init_window();
  absl::Status cleanup();
  absl::StatusOr<vk::raii::ShaderModule>
  create_shader_module(const std::vector<char>& code);
  void transition_image_layout(
    uint32_t image_index,
    vk::ImageLayout old_layout,
    vk::ImageLayout new_layout,
    vk::AccessFlags2 src_access_mask,
    vk::AccessFlags2 dst_access_mask,
    vk::PipelineStageFlags2 src_stage_mask,
    vk::PipelineStageFlags2 dst_stage_mask
  );
  void record_command_buffer(uint32_t image_index);
  absl::Status draw_frame();

  absl::Status create_vulkan_instance();
  absl::Status pick_physical_device();
  absl::Status create_logical_device();
  absl::Status create_swap_chain();
  absl::Status create_image_views();
  absl::Status create_graphics_pipeline();
  absl::Status create_command_pool();
  absl::Status create_command_buffers();
  absl::Status create_sync_objects();

  absl::Status cleanup_swap_chain();
  absl::Status recreate_swap_chain();

  std::vector<const char*> required_device_extension = {
    vk::KHRSwapchainExtensionName,
    vk::KHRSynchronization2ExtensionName
  };

  GLFWwindow* window;
  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;
  vk::raii::PhysicalDevice physical_device = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue queue = nullptr;
  uint32_t queue_index = ~0;
  vk::raii::SurfaceKHR surface = nullptr;
  vk::raii::SwapchainKHR swap_chain = nullptr;
  std::vector<vk::Image> swap_chain_images;
  vk::Extent2D swap_chain_extent;
  vk::SurfaceFormatKHR swap_chain_surface_format;
  std::vector<vk::raii::ImageView> swap_chain_image_views;
  vk::raii::PipelineLayout pipeline_layout = nullptr;
  vk::raii::Pipeline graphics_pipeline = nullptr;
  vk::raii::CommandPool command_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;

  int frame_index = 0;
};

absl::Status Application::init() {
  RETURN_IF_ERROR(this->init_vulkan());
  return absl::OkStatus();
}

absl::Status Application::run() {
  RETURN_IF_ERROR(this->init());
  while (!glfwWindowShouldClose(window)) {
    glfwPollEvents();
    auto _ = this->draw_frame();
  }
  this->device.waitIdle();
  RETURN_IF_ERROR(this->cleanup());
  return absl::OkStatus();
}

std::vector<const char*> get_required_instance_extensions() {
  uint32_t glfw_extension_count = 0;
  auto glfw_extensions =
    glfwGetRequiredInstanceExtensions(&glfw_extension_count);

  std::vector extensions(
    glfw_extensions,
    glfw_extensions + glfw_extension_count
  );

  return extensions;
}

std::vector<const char*> get_required_instance_layers() {
#ifdef NDEBUG
  constexpr bool enable_validation_layers = false;
#else
  constexpr bool enable_validation_layers = true;
#endif
  std::vector<char const*> required_layers;
  if (enable_validation_layers) {
    const std::vector<char const*> validation_layers = {
      "VK_LAYER_KHRONOS_validation"
    };
    required_layers.assign(validation_layers.begin(), validation_layers.end());
  }
  return required_layers;
}

absl::Status Application::pick_physical_device() {
  VK_ASSIGN_OR_RETURN(
    auto physical_devices,
    instance.enumeratePhysicalDevices()
  );
  if (physical_devices.empty()) {
    return absl::InternalError("failed to find GPUs with Vulkan support!");
  }
  for (auto& device : physical_devices) {
    ASSIGN_OR_RETURN(auto is_device_suitable, is_device_suitable(device));
    if (is_device_suitable) {
      this->physical_device = device;
      break;
    }
  }
  return absl::OkStatus();
}

absl::Status Application::create_vulkan_instance() {
  auto app_info = vk::ApplicationInfo()
                    .setPApplicationName("Hello Vulkan")
                    .setApplicationVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setPEngineName("Hierro")
                    .setEngineVersion(VK_MAKE_VERSION(1, 0, 0))
                    .setApiVersion(vk::ApiVersion13);

  auto layers = get_required_instance_layers();

  // Check if the required layers are supported by the Vulkan implementation.
  VK_ASSIGN_OR_RETURN(
    auto layer_properties,
    context.enumerateInstanceLayerProperties()
  );
  auto unsupported_layer_it = std::ranges::find_if(layers, [&](auto& layer) {
    return std::ranges::none_of(layer_properties, [&](auto& layerProperty) {
      return strcmp(layerProperty.layerName, layer) == 0;
    });
  });
  if (unsupported_layer_it != layers.end()) {
    return absl::InternalError(
      "Required layer not supported: " + std::string(*unsupported_layer_it)
    );
  }

  auto extensions = get_required_instance_extensions();
  // Check if the required extensions are supported by the Vulkan implementation.

  VK_ASSIGN_OR_RETURN(
    auto extension_properties,
    context.enumerateInstanceExtensionProperties()
  );
  auto unsupported_property_it = std::ranges::find_if(
    extensions,
    [&extension_properties](auto const& extension) {
      return std::ranges::none_of(
        extension_properties,
        [&](auto const& extensionProperty) {
          return strcmp(extensionProperty.extensionName, extension) == 0;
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
    this->instance,
    this->context.createInstance(create_info)
  );
  return absl::OkStatus();
}

absl::Status Application::create_logical_device() {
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
        this->physical_device.getSurfaceSupportKHR(qfp_index, this->surface)
      );
      if (is_surface_supported) {
        // found a queue family that supports both graphics and present
        this->queue_index = qfp_index;
        break;
      }
    }
  }
  if (this->queue_index == ~0) {
    return absl::InternalError(
      "Could not find a queue for graphics and present -> terminating"
    );
  }

  float queue_priority = 0.5f;
  auto device_queue_create_info = vk::DeviceQueueCreateInfo()
                                    .setQueueFamilyIndex(this->queue_index)
                                    .setQueueCount(1)
                                    .setPQueuePriorities(&queue_priority);
  auto feature_chain = vk::StructureChain<
    vk::PhysicalDeviceFeatures2,
    vk::PhysicalDeviceVulkan13Features,
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT> {
    vk::PhysicalDeviceFeatures2 {},
    vk::PhysicalDeviceVulkan13Features()
      .setDynamicRendering(VK_TRUE)
      .setSynchronization2(vk::True),
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT().setExtendedDynamicState(
      VK_TRUE
    ),
  };

  auto device_create_info =
    vk::DeviceCreateInfo()
      .setPQueueCreateInfos(&device_queue_create_info)
      .setQueueCreateInfoCount(1)
      .setEnabledExtensionCount(
        static_cast<uint32_t>(required_device_extension.size())
      )
      .setPpEnabledExtensionNames(required_device_extension.data())
      .setPNext(&feature_chain.get<vk::PhysicalDeviceFeatures2>());

  VK_ASSIGN_OR_RETURN(
    this->device,
    this->physical_device.createDevice(device_create_info)
  );

  this->queue = this->device.getQueue(this->queue_index, 0);

  return absl::OkStatus();
}

vk::SurfaceFormatKHR choose_swap_surface_format(
  std::vector<vk::SurfaceFormatKHR>& available_formats
) {
  const auto formatIt =
    std::ranges::find_if(available_formats, [](const auto& format) {
      return format.format == vk::Format::eB8G8R8A8Srgb
        && format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
  return formatIt != available_formats.end() ? *formatIt : available_formats[0];
}

vk::PresentModeKHR choose_swap_present_mode(
  std::vector<vk::PresentModeKHR> const& available_present_modes
) {
  return vk::PresentModeKHR::eFifo;
}

vk::Extent2D choose_swap_extent(
  GLFWwindow* window,
  vk::SurfaceCapabilitiesKHR const& capabilities
) {
  if (
    capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max()
  ) {
    return capabilities.currentExtent;
  }
  int width, height;
  glfwGetFramebufferSize(window, &width, &height);

  return { std::clamp<uint32_t>(
             width,
             capabilities.minImageExtent.width,
             capabilities.maxImageExtent.width
           ),
           std::clamp<uint32_t>(
             height,
             capabilities.minImageExtent.height,
             capabilities.maxImageExtent.height
           ) };
}

uint32_t choose_swap_min_image_count(
  vk::SurfaceCapabilitiesKHR const& surface_capabilities
) {
  auto min_image_count = std::max(3u, surface_capabilities.minImageCount);
  if (
    (0 < surface_capabilities.maxImageCount)
    && (surface_capabilities.maxImageCount < min_image_count)
  ) {
    min_image_count = surface_capabilities.maxImageCount;
  }
  return min_image_count;
}

void Application::transition_image_layout(
  uint32_t imageIndex,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  vk::AccessFlags2 src_access_mask,
  vk::AccessFlags2 dst_access_mask,
  vk::PipelineStageFlags2 src_stage_mask,
  vk::PipelineStageFlags2 dst_stage_mask
) {
  auto barrier =
    vk::ImageMemoryBarrier2()
      .setSrcStageMask(src_stage_mask)
      .setSrcAccessMask(src_access_mask)
      .setDstStageMask(dst_stage_mask)
      .setDstAccessMask(dst_access_mask)
      .setOldLayout(old_layout)
      .setNewLayout(new_layout)
      .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
      .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
      .setImage(swap_chain_images[imageIndex])
      .setSubresourceRange(
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1)
      );

  auto dependency_info =
    vk::DependencyInfo().setDependencyFlags({}).setImageMemoryBarriers(barrier);
  this->command_buffers[this->frame_index].pipelineBarrier2(dependency_info);
}

absl::Status Application::create_swap_chain() {
  VK_ASSIGN_OR_RETURN(
    auto surface_capabilities,
    this->physical_device.getSurfaceCapabilitiesKHR(this->surface)
  );
  // choose extent
  this->swap_chain_extent =
    choose_swap_extent(this->window, surface_capabilities);
  // choose min image count
  auto min_image_count = choose_swap_min_image_count(surface_capabilities);
  // choose format
  VK_ASSIGN_OR_RETURN(
    auto available_formats,
    this->physical_device.getSurfaceFormatsKHR(this->surface)
  );
  this->swap_chain_surface_format =
    choose_swap_surface_format(available_formats);

  VK_ASSIGN_OR_RETURN(
    auto available_present_modes,
    this->physical_device.getSurfacePresentModesKHR(*surface)
  );

  auto swap_chain_create_info =
    vk::SwapchainCreateInfoKHR()
      .setSurface(this->surface)
      .setMinImageCount(min_image_count)
      .setImageFormat(swap_chain_surface_format.format)
      .setImageColorSpace(swap_chain_surface_format.colorSpace)
      .setImageExtent(swap_chain_extent)
      .setImageArrayLayers(1)
      .setImageUsage(vk::ImageUsageFlagBits::eColorAttachment)
      .setImageSharingMode(vk::SharingMode::eExclusive)
      .setPreTransform(surface_capabilities.currentTransform)
      .setCompositeAlpha(vk::CompositeAlphaFlagBitsKHR::eOpaque)
      .setClipped(true)
      .setPresentMode(choose_swap_present_mode(available_present_modes))
      .setOldSwapchain(nullptr);

  VK_ASSIGN_OR_RETURN(
    this->swap_chain,
    this->device.createSwapchainKHR(swap_chain_create_info)
  );
  VK_ASSIGN_OR_RETURN(this->swap_chain_images, this->swap_chain.getImages());

  return absl::OkStatus();
}

absl::StatusOr<bool>
Application::is_device_suitable(vk::raii::PhysicalDevice& device) {
  // Check if the physicalDevice supports the Vulkan 1.3 API version
  bool supportsVulkan1_3 =
    device.getProperties().apiVersion >= VK_API_VERSION_1_3;

  // Check if any of the queue families support graphics operations
  auto queueFamilies = device.getQueueFamilyProperties();
  auto supports_graphics =
    std::ranges::any_of(queueFamilies, [](auto const& qfp) {
      return !!(qfp.queueFlags & vk::QueueFlagBits::eGraphics);
    });

  // Check if all required physicalDevice extensions are available
  VK_ASSIGN_OR_RETURN(
    auto available_device_extensions,
    device.enumerateDeviceExtensionProperties()
  );
  auto supports_all_required_extensions = std::ranges::all_of(
    required_device_extension,
    [&available_device_extensions](auto const& required_device_extension) {
      return std::ranges::any_of(
        available_device_extensions,
        [required_device_extension](auto const& availableDeviceExtension) {
          return strcmp(
                   availableDeviceExtension.extensionName,
                   required_device_extension
                 )
            == 0;
        }
      );
    }
  );

  // Check if the physicalDevice supports the required features
  auto features = device.template getFeatures2<
    vk::PhysicalDeviceFeatures2,
    vk::PhysicalDeviceVulkan13Features,
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>();
  bool supports_required_features =
    features.template get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering
    && features
         .template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>()
         .extendedDynamicState;

  // Return true if the physicalDevice meets all the criteria
  return supportsVulkan1_3 && supports_graphics
    && supports_all_required_extensions && supports_required_features;
}

absl::Status Application::create_image_views() {
  auto image_view_create_info =
    vk::ImageViewCreateInfo()
      .setViewType(vk::ImageViewType::e2D)
      .setFormat(swap_chain_surface_format.format)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 });
  for (auto& image : this->swap_chain_images) {
    image_view_create_info.image = image;
    VK_ASSIGN_OR_RETURN(
      auto image_view,
      this->device.createImageView(image_view_create_info)
    );
    this->swap_chain_image_views.emplace_back(std::move(image_view));
  }
  return absl::OkStatus();
}

absl::Status Application::create_graphics_pipeline() {
  ASSIGN_OR_RETURN(auto shader_code, hierro::read_to_bytes("shaders/rect.spv"));
  ASSIGN_OR_RETURN(auto shader_module, this->create_shader_module(shader_code));

  auto vert_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eVertex)
                                  .setModule(shader_module)
                                  .setPName("main");

  auto frag_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eFragment)
                                  .setModule(shader_module)
                                  .setPName("main");

  vk::PipelineShaderStageCreateInfo shaderStages[] = { vert_shader_stage_info,
                                                       frag_shader_stage_info };

  // dynamic state
  std::vector<vk::DynamicState> dynamic_states = { vk::DynamicState::eViewport,
                                                   vk::DynamicState::eScissor };
  auto dynamic_state =
    vk::PipelineDynamicStateCreateInfo()
      .setDynamicStateCount(static_cast<uint32_t>(dynamic_states.size()))
      .setPDynamicStates(dynamic_states.data());

  auto viewport_state =
    vk::PipelineViewportStateCreateInfo().setViewportCount(1).setScissorCount(
      1
    );

  // or static viewport and scissor
  // vk::Viewport viewport { 0.0f,
  //                         0.0f,
  //                         static_cast<float>(swap_chain_extent.width),
  //                         static_cast<float>(swap_chain_extent.height),
  //                         0.0f,
  //                         1.0f };
  // vk::Rect2D scissor { vk::Offset2D { 0, 0 }, swap_chain_extent };

  // vertex input
  auto vertex_input_info = vk::PipelineVertexInputStateCreateInfo();

  // input assembly
  auto input_assembly = vk::PipelineInputAssemblyStateCreateInfo().setTopology(
    vk::PrimitiveTopology::eTriangleList
  );

  // resterizer
  auto rasterizer = vk::PipelineRasterizationStateCreateInfo()
                      .setDepthClampEnable(vk::False)
                      .setRasterizerDiscardEnable(vk::False)
                      .setPolygonMode(vk::PolygonMode::eFill)
                      .setCullMode(vk::CullModeFlagBits::eBack)
                      .setFrontFace(vk::FrontFace::eClockwise)
                      .setDepthBiasEnable(vk::False)
                      .setLineWidth(1.0f);

  auto multisampling = vk::PipelineMultisampleStateCreateInfo()
                         .setRasterizationSamples(vk::SampleCountFlagBits::e1)
                         .setSampleShadingEnable(vk::False);

  // blend
  auto color_blend_attachment =
    vk::PipelineColorBlendAttachmentState()
      .setBlendEnable(vk::True)
      .setColorWriteMask(
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
        | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
      )
      .setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
      .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
      .setColorBlendOp(vk::BlendOp::eAdd)
      .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
      .setDstAlphaBlendFactor(vk::BlendFactor::eZero)
      .setAlphaBlendOp(vk::BlendOp::eAdd);

  auto color_blending = vk::PipelineColorBlendStateCreateInfo()
                          .setLogicOpEnable(vk::False)
                          .setLogicOp(vk::LogicOp::eCopy)
                          .setAttachmentCount(1)
                          .setPAttachments(&color_blend_attachment);

  auto pipeline_layout_info = vk::PipelineLayoutCreateInfo()
                                .setSetLayoutCount(0)
                                .setPushConstantRangeCount(0);
  VK_ASSIGN_OR_RETURN(
    this->pipeline_layout,
    this->device.createPipelineLayout(pipeline_layout_info)
  );

  auto graphics_pipeline_create_info =
    vk::GraphicsPipelineCreateInfo()
      .setStageCount(2)
      .setPStages(shaderStages)
      .setPVertexInputState(&vertex_input_info)
      .setPInputAssemblyState(&input_assembly)
      .setPViewportState(&viewport_state)
      .setPRasterizationState(&rasterizer)
      .setPMultisampleState(&multisampling)
      .setPColorBlendState(&color_blending)
      .setPDynamicState(&dynamic_state)
      .setLayout(pipeline_layout)
      .setRenderPass(nullptr)
      .setSubpass(0);

  auto pipeline_rendering_create_info =
    vk::PipelineRenderingCreateInfo()
      .setColorAttachmentCount(1)
      .setPColorAttachmentFormats(&swap_chain_surface_format.format);

  vk::StructureChain<
    vk::GraphicsPipelineCreateInfo,
    vk::PipelineRenderingCreateInfo>
    pipeline_create_info_chain = { graphics_pipeline_create_info,
                                   pipeline_rendering_create_info };

  VK_ASSIGN_OR_RETURN(
    this->graphics_pipeline,
    device.createGraphicsPipeline(
      nullptr,
      pipeline_create_info_chain.get<vk::GraphicsPipelineCreateInfo>()
    )
  );
  return absl::OkStatus();
}

absl::Status Application::create_command_pool() {
  auto pool_info =
    vk::CommandPoolCreateInfo()
      .setFlags(vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
      .setQueueFamilyIndex(this->queue_index);
  VK_ASSIGN_OR_RETURN(
    this->command_pool,
    this->device.createCommandPool(pool_info)
  );
  return absl::OkStatus();
}

absl::Status Application::create_command_buffers() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(MAX_FRAMES_IN_FLIGHT);

  VK_ASSIGN_OR_RETURN(
    auto command_buffers,
    device.allocateCommandBuffers(alloc_info)
  );

  this->command_buffers = std::move(command_buffers);
  return absl::OkStatus();
}

absl::Status Application::create_sync_objects() {
  for (size_t i = 0; i < this->swap_chain_images.size(); i++) {
    VK_ASSIGN_OR_RETURN(
      auto render_finished_semaphore,
      device.createSemaphore(vk::SemaphoreCreateInfo())
    );
    this->render_finished_semaphores.emplace_back(
      std::move(render_finished_semaphore)
    );
  }

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    VK_ASSIGN_OR_RETURN(
      auto present_complete_semaphore,
      device.createSemaphore(vk::SemaphoreCreateInfo())
    );

    this->present_complete_semaphores.emplace_back(
      std::move(present_complete_semaphore)
    );

    VK_ASSIGN_OR_RETURN(
      auto in_flight_fence,
      device.createFence(
        vk::FenceCreateInfo().setFlags(vk::FenceCreateFlagBits::eSignaled)
      )
    );

    this->in_flight_fences.emplace_back(std::move(in_flight_fence));
  }
  return absl::OkStatus();
}

absl::Status Application::init_vulkan() {
  this->init_window();

  RETURN_IF_ERROR(this->create_vulkan_instance());
  RETURN_IF_ERROR(this->init_surface());
  RETURN_IF_ERROR(this->pick_physical_device());
  RETURN_IF_ERROR(this->create_logical_device());
  RETURN_IF_ERROR(this->create_swap_chain());
  RETURN_IF_ERROR(this->create_image_views());
  RETURN_IF_ERROR(this->create_graphics_pipeline());
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_sync_objects());

  return absl::OkStatus();
}

void Application::record_command_buffer(uint32_t image_index) {
  this->command_buffers[this->frame_index].begin({});

  // Before starting rendering, transition the swapchain image to vk::ImageLayout::eColorAttachmentOptimal
  transition_image_layout(
    image_index,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eColorAttachmentOptimal,
    {}, // srcAccessMask (no need to wait for previous operations)
    vk::AccessFlagBits2::eColorAttachmentWrite, // dstAccessMask
    vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
    vk::PipelineStageFlagBits2::eColorAttachmentOutput // dstStage
  );

  auto clear_color =
    vk::ClearValue().setColor(vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f));

  auto attachment_info =
    vk::RenderingAttachmentInfo()
      .setImageView(swap_chain_image_views[image_index])
      .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
      .setLoadOp(vk::AttachmentLoadOp::eClear)
      .setStoreOp(vk::AttachmentStoreOp::eStore)
      .setClearValue(clear_color);

  auto rendering_info =
    vk::RenderingInfo()
      .setRenderArea(vk::Rect2D({ 0, 0 }, this->swap_chain_extent))
      .setLayerCount(1)
      .setColorAttachments(attachment_info);

  this->command_buffers[this->frame_index].beginRendering(rendering_info);

  this->command_buffers[this->frame_index].bindPipeline(
    vk::PipelineBindPoint::eGraphics,
    *this->graphics_pipeline
  );

  this->command_buffers[this->frame_index].setViewport(
    0,
    vk::Viewport(
      0.0f,
      0.0f,
      static_cast<float>(this->swap_chain_extent.width),
      static_cast<float>(this->swap_chain_extent.height),
      0.0f,
      1.0f
    )
  );
  this->command_buffers[this->frame_index].setScissor(
    0,
    vk::Rect2D(vk::Offset2D(0, 0), this->swap_chain_extent)
  );

  this->command_buffers[this->frame_index].draw(3, 1, 0, 0);

  this->command_buffers[this->frame_index].endRendering();

  // After rendering, transition the swapchain image to vk::ImageLayout::ePresentSrcKHR
  transition_image_layout(
    image_index,
    vk::ImageLayout::eColorAttachmentOptimal,
    vk::ImageLayout::ePresentSrcKHR,
    vk::AccessFlagBits2::eColorAttachmentWrite, // srcAccessMask
    {}, // dstAccessMask
    vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
    vk::PipelineStageFlagBits2::eBottomOfPipe // dstStage
  );

  this->command_buffers[this->frame_index].end();
}

absl::StatusOr<vk::raii::ShaderModule>
Application::create_shader_module(const std::vector<char>& code) {
  auto create_info =
    vk::ShaderModuleCreateInfo()
      .setCodeSize(code.size() * sizeof(char))
      .setPCode(reinterpret_cast<const uint32_t*>(code.data()));
  VK_ASSIGN_OR_RETURN(
    auto shader_module,
    this->device.createShaderModule(create_info)
  );
  return shader_module;
}

absl::Status Application::init_surface() {
  VkSurfaceKHR _surface;
  if (
    glfwCreateWindowSurface(*this->instance, this->window, nullptr, &_surface)
    != 0
  ) {
    return absl::InternalError("failed to create window surface!");
  }
  this->surface = vk::raii::SurfaceKHR(instance, _surface);
  return absl::OkStatus();
}

static void
framebuffer_resize_callback(GLFWwindow* window, int width, int height) {
  auto app = reinterpret_cast<Application*>(glfwGetWindowUserPointer(window));
  app->framebuffer_resized = true;
}

void Application::init_window() {
  glfwInit();

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  constexpr uint32_t WIDTH = 800;
  constexpr uint32_t HEIGHT = 600;

  this->window = glfwCreateWindow(WIDTH, HEIGHT, "Hierro", nullptr, nullptr);
  glfwSetWindowUserPointer(this->window, this);
  glfwSetFramebufferSizeCallback(this->window, framebuffer_resize_callback);
}

absl::Status Application::draw_frame() {
  auto fence_result = device.waitForFences(
    *this->in_flight_fences[this->frame_index],
    vk::True,
    UINT64_MAX
  );
  if (fence_result != vk::Result::eSuccess) {
    return absl::InternalError("failed to wait for fence!");
  }

  auto [result, image_index] = this->swap_chain.acquireNextImage(
    UINT64_MAX,
    *this->present_complete_semaphores[this->frame_index],
    nullptr
  );

  // check result
  if (result == vk::Result::eErrorOutOfDateKHR) {
    RETURN_IF_ERROR(this->recreate_swap_chain());
    return absl::OkStatus();
  }
  if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
    assert(result == vk::Result::eTimeout || result == vk::Result::eNotReady);
    return absl::InternalError("failed to acquire swap chain image!");
  }

  device.resetFences(*this->in_flight_fences[this->frame_index]);

  this->command_buffers[this->frame_index].reset();
  this->record_command_buffer(image_index);

  vk::PipelineStageFlags wait_dst_stage_mask =
    vk::PipelineStageFlagBits::eColorAttachmentOutput;

  auto submit_info =
    vk::SubmitInfo()
      .setWaitSemaphoreCount(1)
      .setWaitSemaphores(*this->present_complete_semaphores[this->frame_index])
      .setWaitDstStageMask(wait_dst_stage_mask)
      .setCommandBuffers(*this->command_buffers[this->frame_index])
      .setSignalSemaphoreCount(1)
      .setSignalSemaphores(*this->render_finished_semaphores[image_index]);

  this->queue.submit(submit_info, *this->in_flight_fences[this->frame_index]);

  auto present_info =
    vk::PresentInfoKHR()
      .setWaitSemaphoreCount(1)
      .setWaitSemaphores(*this->render_finished_semaphores[image_index])
      .setSwapchainCount(1)
      .setSwapchains(*this->swap_chain)
      .setPImageIndices(&image_index);

  result = queue.presentKHR(present_info);

  if (
    (result == vk::Result::eSuboptimalKHR)
    || (result == vk::Result::eErrorOutOfDateKHR || this->framebuffer_resized)
  ) {
    this->framebuffer_resized = false;
    RETURN_IF_ERROR(this->recreate_swap_chain());
  } else {
    // There are no other success codes than eSuccess; on any error code, presentKHR already threw an exception.
    assert(result == vk::Result::eSuccess);
  }

  this->frame_index = (this->frame_index + 1) % MAX_FRAMES_IN_FLIGHT;

  return absl::OkStatus();
}

absl::Status Application::cleanup() {
  RETURN_IF_ERROR(this->cleanup_swap_chain());
  glfwDestroyWindow(window);
  glfwTerminate();
  return absl::OkStatus();
}

absl::Status Application::cleanup_swap_chain() {
  this->swap_chain_image_views.clear();
  this->swap_chain = nullptr;
  return absl::OkStatus();
}

absl::Status Application::recreate_swap_chain() {
  int width = 0, height = 0;
  glfwGetFramebufferSize(window, &width, &height);
  while (width == 0 || height == 0) {
    glfwGetFramebufferSize(window, &width, &height);
    glfwWaitEvents();
  }
  this->device.waitIdle();
  RETURN_IF_ERROR(this->cleanup_swap_chain());
  RETURN_IF_ERROR(this->create_swap_chain());
  RETURN_IF_ERROR(this->create_image_views());
  return absl::OkStatus();
}

int main() {
  Application app;
  if (auto status = app.run(); !status.ok()) {
    std::println("{}", status.ToString());
  }
}
