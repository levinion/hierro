#include "hierro/renderer.hpp"
#include "hierro/fs.hpp"

namespace hierro {

absl::Status Renderer::init() {
  RETURN_IF_ERROR(this->init_vulkan());
  return absl::OkStatus();
}

absl::Status Renderer::run() {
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

absl::Status Renderer::pick_physical_device() {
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
      this->msaa_samples = this->get_max_usable_sample_count();
      break;
    }
  }
  return absl::OkStatus();
}

absl::Status Renderer::create_vulkan_instance() {
  auto app_info = vk::ApplicationInfo()
                    .setPApplicationName("Hello Vulkan")
                    .setApiVersion(VK_MAKE_VERSION(1, 0, 0))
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

absl::Status Renderer::create_logical_device() {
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
  auto feature_chain = vk::StructureChain {
    vk::PhysicalDeviceFeatures2().setFeatures(
      vk::PhysicalDeviceFeatures()
        .setSamplerAnisotropy(vk::True)
        .setSampleRateShading(vk::True)
    ),
    vk::PhysicalDeviceVulkan13Features()
      .setDynamicRendering(vk::True)
      .setSynchronization2(vk::True),
    vk::PhysicalDeviceVulkan11Features().setShaderDrawParameters(vk::True),
    vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT().setExtendedDynamicState(
      vk::True
    )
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

void Renderer::transition_image_layout(
  vk::Image image,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  vk::AccessFlags2 src_access_mask,
  vk::AccessFlags2 dst_access_mask,
  vk::PipelineStageFlags2 src_stage_mask,
  vk::PipelineStageFlags2 dst_stage_mask,
  vk::ImageAspectFlags image_aspect_flags
) {
  auto barrier = vk::ImageMemoryBarrier2()
                   .setSrcStageMask(src_stage_mask)
                   .setSrcAccessMask(src_access_mask)
                   .setDstStageMask(dst_stage_mask)
                   .setDstAccessMask(dst_access_mask)
                   .setOldLayout(old_layout)
                   .setNewLayout(new_layout)
                   .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
                   .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
                   .setImage(image)
                   .setSubresourceRange(
                     vk::ImageSubresourceRange()
                       .setAspectMask(image_aspect_flags)
                       .setBaseMipLevel(0)
                       .setLevelCount(1)
                       .setLayerCount(1)
                   );
  auto dependency_info = vk::DependencyInfo()
                           .setDependencyFlags({})
                           .setImageMemoryBarrierCount(1)
                           .setPImageMemoryBarriers(&barrier);
  this->command_buffers[frame_index].pipelineBarrier2(dependency_info);
}

absl::Status Renderer::transition_image_layout(
  vk::raii::Image& image,
  vk::ImageLayout old_layout,
  vk::ImageLayout new_layout,
  uint32_t mip_levels
) {
  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());

  auto barrier = vk::ImageMemoryBarrier()
                   .setOldLayout(old_layout)
                   .setNewLayout(new_layout)
                   .setSrcQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
                   .setDstQueueFamilyIndex(VK_QUEUE_FAMILY_IGNORED)
                   .setImage(image)
                   .setSubresourceRange(
                     vk::ImageSubresourceRange(
                       vk::ImageAspectFlagBits::eColor,
                       0,
                       mip_levels,
                       0,
                       1
                     )
                   );

  vk::PipelineStageFlags source_stage;
  vk::PipelineStageFlags destination_stage;

  if (
    old_layout == vk::ImageLayout::eUndefined
    && new_layout == vk::ImageLayout::eTransferDstOptimal
  ) {
    barrier.srcAccessMask = {};
    barrier.dstAccessMask = vk::AccessFlagBits::eTransferWrite;

    source_stage = vk::PipelineStageFlagBits::eTopOfPipe;
    destination_stage = vk::PipelineStageFlagBits::eTransfer;
  } else if (
    old_layout == vk::ImageLayout::eTransferDstOptimal
    && new_layout == vk::ImageLayout::eShaderReadOnlyOptimal
  ) {
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

    source_stage = vk::PipelineStageFlagBits::eTransfer;
    destination_stage = vk::PipelineStageFlagBits::eFragmentShader;
  } else {
    return absl::InternalError("unsupported layout transition!");
  }

  command_buffer
    .pipelineBarrier(source_stage, destination_stage, {}, {}, {}, barrier);

  this->end_single_time_commands(std::move(command_buffer));

  return absl::OkStatus();
}

absl::Status Renderer::create_swap_chain() {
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
Renderer::is_device_suitable(vk::raii::PhysicalDevice& device) {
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
    features.template get<vk::PhysicalDeviceFeatures2>()
      .features.samplerAnisotropy
    && features.template get<vk::PhysicalDeviceVulkan13Features>()
         .dynamicRendering
    && features.template get<vk::PhysicalDeviceVulkan13Features>()
         .synchronization2
    && features
         .template get<vk::PhysicalDeviceExtendedDynamicStateFeaturesEXT>()
         .extendedDynamicState;

  // Return true if the physicalDevice meets all the criteria
  return supportsVulkan1_3 && supports_graphics
    && supports_all_required_extensions && supports_required_features;
}

absl::Status Renderer::create_image_views() {
  this->swap_chain_image_views.reserve(this->swap_chain_images.size());
  for (auto& image : this->swap_chain_images) {
    ASSIGN_OR_RETURN(
      auto image_view,
      this->create_image_view(
        image,
        this->swap_chain_surface_format.format,
        vk::ImageAspectFlagBits::eColor,
        1
      )
    );
    this->swap_chain_image_views.emplace_back(std::move(image_view));
  }
  return absl::OkStatus();
}

absl::Status Renderer::create_graphics_pipeline() {
  ASSIGN_OR_RETURN(auto shader_code, hierro::read_to_bytes("shaders/rect.spv"));
  ASSIGN_OR_RETURN(auto shader_module, this->create_shader_module(shader_code));

  auto vert_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eVertex)
                                  .setModule(shader_module)
                                  .setPName("vertMain");

  auto frag_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eFragment)
                                  .setModule(shader_module)
                                  .setPName("fragMain");

  vk::PipelineShaderStageCreateInfo shader_stages[] = {
    vert_shader_stage_info,
    frag_shader_stage_info
  };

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
  auto binding_description = Vertex::get_binding_description();
  auto attribute_descriptions = Vertex::get_attribute_descriptions();
  auto vertex_input_info =
    vk::PipelineVertexInputStateCreateInfo()
      .setVertexBindingDescriptionCount(1)
      .setPVertexBindingDescriptions(&binding_description)
      .setVertexAttributeDescriptionCount(attribute_descriptions.size())
      .setPVertexAttributeDescriptions(attribute_descriptions.data());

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
                      .setFrontFace(vk::FrontFace::eCounterClockwise)
                      .setDepthBiasEnable(vk::False)
                      .setLineWidth(1.0f);

  auto multisampling = vk::PipelineMultisampleStateCreateInfo()
                         .setRasterizationSamples(this->msaa_samples)
                         .setSampleShadingEnable(vk::True);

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
                                .setSetLayoutCount(1)
                                .setPSetLayouts(&*this->descriptor_set_layout)
                                .setPushConstantRangeCount(0);
  VK_ASSIGN_OR_RETURN(
    this->pipeline_layout,
    this->device.createPipelineLayout(pipeline_layout_info)
  );

  auto depth_stencil = vk::PipelineDepthStencilStateCreateInfo()
                         .setDepthTestEnable(vk::True)
                         .setDepthWriteEnable(vk::True)
                         .setDepthCompareOp(vk::CompareOp::eLess)
                         .setDepthBoundsTestEnable(vk::False)
                         .setStencilTestEnable(vk::False);

  auto graphics_pipeline_create_info =
    vk::GraphicsPipelineCreateInfo()
      .setStageCount(2)
      .setPStages(shader_stages)
      .setPVertexInputState(&vertex_input_info)
      .setPInputAssemblyState(&input_assembly)
      .setPViewportState(&viewport_state)
      .setPRasterizationState(&rasterizer)
      .setPMultisampleState(&multisampling)
      .setPColorBlendState(&color_blending)
      .setPDynamicState(&dynamic_state)
      .setLayout(pipeline_layout)
      .setRenderPass(nullptr)
      .setSubpass(0)
      .setPDepthStencilState(&depth_stencil);

  auto depth_format = vk::Format::eD32Sfloat;

  auto pipeline_rendering_create_info =
    vk::PipelineRenderingCreateInfo()
      .setColorAttachmentCount(1)
      .setPColorAttachmentFormats(&swap_chain_surface_format.format)
      .setDepthAttachmentFormat(depth_format);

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

absl::Status Renderer::create_command_pool() {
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

absl::Status Renderer::create_command_buffers() {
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

absl::Status Renderer::create_sync_objects() {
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

absl::Status Renderer::init_vulkan() {
  this->init_window();

  RETURN_IF_ERROR(this->create_vulkan_instance());
  RETURN_IF_ERROR(this->init_surface());
  RETURN_IF_ERROR(this->pick_physical_device());
  RETURN_IF_ERROR(this->create_logical_device());
  RETURN_IF_ERROR(this->create_swap_chain());
  RETURN_IF_ERROR(this->create_image_views());
  RETURN_IF_ERROR(this->create_descriptor_set_layout());
  RETURN_IF_ERROR(this->create_graphics_pipeline());
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_texture_image());
  RETURN_IF_ERROR(this->create_texture_image_view());
  RETURN_IF_ERROR(this->create_texture_sampler());
  RETURN_IF_ERROR(this->create_depth_resources());
  RETURN_IF_ERROR(this->create_color_resources());
  RETURN_IF_ERROR(this->load_model());
  RETURN_IF_ERROR(this->create_vertex_buffer());
  RETURN_IF_ERROR(this->create_index_buffer());
  RETURN_IF_ERROR(this->create_uniform_buffers());
  RETURN_IF_ERROR(this->create_descriptor_pool());
  RETURN_IF_ERROR(this->create_descriptor_sets());
  RETURN_IF_ERROR(this->create_sync_objects());

  return absl::OkStatus();
}

void Renderer::record_command_buffer(uint32_t image_index) {
  auto& command_buffer = this->command_buffers[this->frame_index];

  command_buffer.begin({});

  // Before starting rendering, transition the swapchain image to vk::ImageLayout::eColorAttachmentOptimal
  this->transition_image_layout(
    this->swap_chain_images[image_index],
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eColorAttachmentOptimal,
    {}, // srcAccessMask (no need to wait for previous operations)
    vk::AccessFlagBits2::eColorAttachmentWrite, // dstAccessMask
    vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
    vk::PipelineStageFlagBits2::eColorAttachmentOutput, // dstStage
    vk::ImageAspectFlagBits::eColor
  );

  this->transition_image_layout(
    *this->depth_image.image,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eDepthAttachmentOptimal,
    vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
    vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
    vk::PipelineStageFlagBits2::eEarlyFragmentTests
      | vk::PipelineStageFlagBits2::eLateFragmentTests,
    vk::PipelineStageFlagBits2::eEarlyFragmentTests
      | vk::PipelineStageFlagBits2::eLateFragmentTests,
    vk::ImageAspectFlagBits::eDepth
  );

  auto clear_color =
    vk::ClearValue().setColor(vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f));
  auto clear_depth =
    vk::ClearValue().setDepthStencil(vk::ClearDepthStencilValue(1.0f, 0));

  auto color_attachment_info =
    vk::RenderingAttachmentInfo()
      .setImageView(this->color_image_view)
      .setImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
      .setResolveMode(vk::ResolveModeFlagBits::eAverage)
      .setResolveImageView(this->swap_chain_image_views[image_index])
      .setResolveImageLayout(vk::ImageLayout::eColorAttachmentOptimal)
      .setLoadOp(vk::AttachmentLoadOp::eClear)
      .setStoreOp(vk::AttachmentStoreOp::eStore)
      .setClearValue(clear_color);

  auto depth_attachment_info =
    vk::RenderingAttachmentInfo()
      .setImageView(this->depth_image_view)
      .setImageLayout(vk::ImageLayout::eDepthAttachmentOptimal)
      .setLoadOp(vk::AttachmentLoadOp::eClear)
      .setStoreOp(vk::AttachmentStoreOp::eDontCare)
      .setClearValue(clear_depth);

  auto rendering_info =
    vk::RenderingInfo()
      .setRenderArea(vk::Rect2D({ 0, 0 }, this->swap_chain_extent))
      .setLayerCount(1)
      .setColorAttachments(color_attachment_info)
      .setPDepthAttachment(&depth_attachment_info);

  command_buffer.beginRendering(rendering_info);

  command_buffer.bindPipeline(
    vk::PipelineBindPoint::eGraphics,
    *this->graphics_pipeline
  );

  command_buffer.setViewport(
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
  command_buffer.setScissor(
    0,
    vk::Rect2D(vk::Offset2D(0, 0), this->swap_chain_extent)
  );

  command_buffer.bindVertexBuffers(0, *this->vertex_buffer.buffer, { 0 });

  command_buffer
    .bindIndexBuffer(*this->index_buffer.buffer, 0, vk::IndexType::eUint16);

  command_buffer.bindDescriptorSets(
    vk::PipelineBindPoint::eGraphics,
    this->pipeline_layout,
    0,
    *this->descriptor_sets[this->frame_index],
    nullptr
  );

  command_buffer.drawIndexed(indices.size(), 1, 0, 0, 0);

  command_buffer.endRendering();

  // After rendering, transition the swapchain image to vk::ImageLayout::ePresentSrcKHR
  transition_image_layout(
    this->swap_chain_images[image_index],
    vk::ImageLayout::eColorAttachmentOptimal,
    vk::ImageLayout::ePresentSrcKHR,
    vk::AccessFlagBits2::eColorAttachmentWrite, // srcAccessMask
    {}, // dstAccessMask
    vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
    vk::PipelineStageFlagBits2::eBottomOfPipe, // dstStage
    vk::ImageAspectFlagBits::eColor
  );

  command_buffer.end();
}

absl::StatusOr<vk::raii::ShaderModule>
Renderer::create_shader_module(const std::vector<char>& code) {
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

absl::Status Renderer::init_surface() {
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

void Renderer::init_window() {
  glfwInit();

  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

  constexpr uint32_t WIDTH = 800;
  constexpr uint32_t HEIGHT = 600;

  this->window = glfwCreateWindow(WIDTH, HEIGHT, "Hierro", nullptr, nullptr);
  glfwSetWindowUserPointer(this->window, this);
  glfwSetFramebufferSizeCallback(
    this->window,
    [](GLFWwindow* window, int width, int height) {
      auto app = reinterpret_cast<Renderer*>(glfwGetWindowUserPointer(window));
      app->framebuffer_resized = true;
    }
  );
}

absl::Status Renderer::draw_frame() {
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

  RETURN_IF_ERROR(this->update_uniform_buffer(this->frame_index));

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

absl::Status Renderer::cleanup() {
  RETURN_IF_ERROR(this->cleanup_swap_chain());
  glfwDestroyWindow(window);
  glfwTerminate();
  return absl::OkStatus();
}

absl::Status Renderer::cleanup_swap_chain() {
  this->swap_chain_image_views.clear();
  this->swap_chain = nullptr;
  return absl::OkStatus();
}

absl::Status Renderer::recreate_swap_chain() {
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
  RETURN_IF_ERROR(this->create_depth_resources());
  RETURN_IF_ERROR(this->create_color_resources());
  return absl::OkStatus();
}

absl::Status Renderer::create_vertex_buffer() {
  vk::DeviceSize buffer_size = sizeof(vertices[0]) * vertices.size();
  ASSIGN_OR_RETURN(
    auto staging_buffer,
    this->create_buffer(
      buffer_size,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible
    )
  );
  RETURN_IF_ERROR(staging_buffer.map(buffer_size));
  staging_buffer.write(vertices.data(), buffer_size);
  staging_buffer.unmap();

  ASSIGN_OR_RETURN(
    this->vertex_buffer,
    this->create_buffer(
      buffer_size,
      vk::BufferUsageFlagBits::eVertexBuffer
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal
    )
  );

  return this->copy_buffer(staging_buffer, this->vertex_buffer, buffer_size);
}

absl::StatusOr<uint32_t> Renderer::find_memory_type(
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

absl::StatusOr<Buffer> Renderer::create_buffer(
  vk::DeviceSize size,
  vk::BufferUsageFlags usage,
  vk::MemoryPropertyFlags properties
) {
  Buffer buffer;

  auto buffer_info =
    vk::BufferCreateInfo().setSize(size).setUsage(usage).setSharingMode(
      vk::SharingMode::eExclusive
    );
  VK_ASSIGN_OR_RETURN(buffer.buffer, device.createBuffer(buffer_info));

  // allocte memory
  auto mem_requirements = buffer.buffer.getMemoryRequirements();
  ASSIGN_OR_RETURN(
    auto mem_type_index,
    this->find_memory_type(mem_requirements.memoryTypeBits, properties)
  );

  auto memory_allocate_info = vk::MemoryAllocateInfo()
                                .setAllocationSize(mem_requirements.size)
                                .setMemoryTypeIndex(mem_type_index);

  VK_ASSIGN_OR_RETURN(
    buffer.memory,
    this->device.allocateMemory(memory_allocate_info)
  );

  buffer.buffer.bindMemory(buffer.memory, 0);

  return buffer;
}

absl::Status Renderer::copy_buffer(
  Buffer& src_buffer,
  Buffer& dst_buffer,
  vk::DeviceSize size
) {
  ASSIGN_OR_RETURN(
    auto command_copy_buffer,
    this->begin_single_time_commands()
  );

  command_copy_buffer.copyBuffer(
    *src_buffer.buffer,
    *dst_buffer.buffer,
    vk::BufferCopy().setSrcOffset(0).setSrcOffset(0).setSize(size)
  );

  this->end_single_time_commands(std::move(command_copy_buffer));

  return absl::OkStatus();
}

absl::Status Renderer::create_index_buffer() {
  vk::DeviceSize buffer_size = sizeof(indices[0]) * indices.size();
  ASSIGN_OR_RETURN(
    auto staging_buffer,
    this->create_buffer(
      buffer_size,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible
    )
  );
  RETURN_IF_ERROR(staging_buffer.map(buffer_size));
  staging_buffer.write(indices.data(), buffer_size);
  staging_buffer.unmap();

  ASSIGN_OR_RETURN(
    this->index_buffer,
    this->create_buffer(
      buffer_size,
      vk::BufferUsageFlagBits::eIndexBuffer
        | vk::BufferUsageFlagBits::eTransferDst,
      vk::MemoryPropertyFlagBits::eDeviceLocal
    )
  );

  return this->copy_buffer(staging_buffer, this->index_buffer, buffer_size);
}

absl::Status Renderer::create_descriptor_set_layout() {
  std::array<vk::DescriptorSetLayoutBinding, 2> bindings {
    vk::DescriptorSetLayoutBinding()
      .setBinding(0)
      .setDescriptorCount(1)
      .setDescriptorType(vk::DescriptorType::eUniformBuffer)
      .setStageFlags(vk::ShaderStageFlagBits::eVertex),
    vk::DescriptorSetLayoutBinding()
      .setBinding(1)
      .setDescriptorCount(1)
      .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
      .setStageFlags(vk::ShaderStageFlagBits::eFragment),
  };

  auto layout_info = vk::DescriptorSetLayoutCreateInfo()
                       .setBindingCount(bindings.size())
                       .setPBindings(bindings.data());
  VK_ASSIGN_OR_RETURN(
    this->descriptor_set_layout,
    this->device.createDescriptorSetLayout(layout_info)
  );

  return absl::OkStatus();
}

absl::Status Renderer::create_uniform_buffers() {
  this->uniform_buffers.clear();
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    auto buffer_size = sizeof(UniformBufferObject);
    ASSIGN_OR_RETURN(
      auto buffer,
      this->create_buffer(
        buffer_size,
        vk::BufferUsageFlagBits::eUniformBuffer,
        vk::MemoryPropertyFlagBits::eHostVisible
          | vk::MemoryPropertyFlagBits::eHostCoherent
      )
    );
    RETURN_IF_ERROR(buffer.map(buffer_size));
    this->uniform_buffers.emplace_back(std::move(buffer));
  }
  return absl::OkStatus();
}

absl::Status Renderer::update_uniform_buffer(uint32_t current_image) {
  static auto start_time = std::chrono::high_resolution_clock::now();

  auto current_time = std::chrono::high_resolution_clock::now();
  float time = std::chrono::duration<float, std::chrono::seconds::period>(
                 current_time - start_time
  )
                 .count();

  UniformBufferObject ubo {};
  ubo.model = glm::rotate(
    glm::mat4(1.0f),
    time * glm::radians(90.0f),
    glm::vec3(0.0f, 0.0f, 1.0f)
  );
  ubo.view = glm::lookAt(
    glm::vec3(2.0f, 2.0f, 2.0f),
    glm::vec3(0.0f, 0.0f, 0.0f),
    glm::vec3(0.0f, 0.0f, 1.0f)
  );
  ubo.proj = glm::perspective(
    glm::radians(45.0f),
    static_cast<float>(this->swap_chain_extent.width)
      / static_cast<float>(this->swap_chain_extent.height),
    0.1f,
    10.0f
  );
  // y = -y
  ubo.proj[1][1] *= -1;
  this->uniform_buffers[current_image].write(&ubo, sizeof(ubo));

  return absl::OkStatus();
}

absl::Status Renderer::create_descriptor_pool() {
  auto pool_size =
    std::array { vk::DescriptorPoolSize()
                   .setDescriptorCount(MAX_FRAMES_IN_FLIGHT)
                   .setType(vk::DescriptorType::eUniformBuffer),
                 vk::DescriptorPoolSize()
                   .setDescriptorCount(MAX_FRAMES_IN_FLIGHT)
                   .setType(vk::DescriptorType::eCombinedImageSampler) };
  auto pool_info =
    vk::DescriptorPoolCreateInfo()
      .setFlags(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet)
      .setMaxSets(MAX_FRAMES_IN_FLIGHT)
      .setPoolSizeCount(pool_size.size())
      .setPPoolSizes(pool_size.data());

  VK_ASSIGN_OR_RETURN(
    this->descriptor_pool,
    this->device.createDescriptorPool(pool_info)
  );

  return absl::OkStatus();
}

absl::Status Renderer::create_descriptor_sets() {
  std::vector<vk::DescriptorSetLayout> layouts(
    MAX_FRAMES_IN_FLIGHT,
    *this->descriptor_set_layout
  );
  auto alloc_info = vk::DescriptorSetAllocateInfo()
                      .setDescriptorPool(this->descriptor_pool)
                      .setDescriptorSetCount(layouts.size())
                      .setPSetLayouts(layouts.data());
  VK_ASSIGN_OR_RETURN(
    this->descriptor_sets,
    this->device.allocateDescriptorSets(alloc_info)
  );

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    auto buffer_info = vk::DescriptorBufferInfo()
                         .setBuffer(this->uniform_buffers[i].buffer)
                         .setOffset(0)
                         .setRange(sizeof(UniformBufferObject));
    auto image_info =
      vk::DescriptorImageInfo()
        .setSampler(this->texture_sampler)
        .setImageView(this->texture_image_view)
        .setImageLayout(vk::ImageLayout::eShaderReadOnlyOptimal);

    auto descriptor_writes = std::array {
      vk::WriteDescriptorSet()
        .setDstSet(this->descriptor_sets[i])
        .setDstBinding(0)
        .setDstArrayElement(0)
        .setDescriptorCount(1)
        .setDescriptorType(vk::DescriptorType::eUniformBuffer)
        .setPBufferInfo(&buffer_info),
      vk::WriteDescriptorSet()
        .setDstSet(this->descriptor_sets[i])
        .setDstBinding(1)
        .setDstArrayElement(0)
        .setDescriptorCount(1)
        .setDescriptorType(vk::DescriptorType::eCombinedImageSampler)
        .setPImageInfo(&image_info)
    };
    this->device.updateDescriptorSets(descriptor_writes, {});
  };

  return absl::OkStatus();
}

absl::Status Renderer::create_texture_image() {
  int tex_width, tex_height, tex_channels;
  stbi_uc* pixels = stbi_load(
    "textures/viking_room.png",
    &tex_width,
    &tex_height,
    &tex_channels,
    STBI_rgb_alpha
  );
  vk::DeviceSize image_size = tex_width * tex_height * 4;

  if (!pixels) {
    return absl::InternalError("failed to load texture image!");
  }

  this->mip_levels = static_cast<uint32_t>(
                       std::floor(std::log2(std::max(tex_width, tex_height)))
                     )
    + 1;

  ASSIGN_OR_RETURN(
    auto staging_buffer,
    this->create_buffer(
      image_size,
      vk::BufferUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eHostVisible
        | vk::MemoryPropertyFlagBits::eHostCoherent
    )
  );

  RETURN_IF_ERROR(staging_buffer.map(image_size));
  staging_buffer.write(pixels, image_size);
  staging_buffer.unmap();

  stbi_image_free(pixels);

  ASSIGN_OR_RETURN(
    this->texture_image,
    this->create_image(
      tex_width,
      tex_height,
      vk::Format::eR8G8B8A8Srgb,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled
        | vk::ImageUsageFlagBits::eTransferSrc,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      this->mip_levels,
      vk::SampleCountFlagBits::e1
    )
  );

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
  RETURN_IF_ERROR(this->transition_image_layout(
    texture_image.image,
    vk::ImageLayout::eUndefined,
    vk::ImageLayout::eTransferDstOptimal,
    this->mip_levels
  ));
  RETURN_IF_ERROR(this->copy_buffer_to_image(
    command_buffer,
    staging_buffer.buffer,
    texture_image.image,
    tex_width,
    tex_height
  ));
  // this->transition_image_layout(
  //   command_buffer,
  //   texture_image.image,
  //   vk::ImageLayout::eTransferDstOptimal,
  //   vk::ImageLayout::eShaderReadOnlyOptimal
  // );

  RETURN_IF_ERROR(this->generate_mipmaps(
    this->texture_image.image,
    vk::Format::eR8G8B8A8Srgb,
    tex_width,
    tex_height,
    this->mip_levels
  ));

  this->end_single_time_commands(std::move(command_buffer));
  return absl::OkStatus();
}

absl::StatusOr<Image> Renderer::create_image(
  uint32_t width,
  uint32_t height,
  vk::Format format,
  vk::ImageTiling tiling,
  vk::ImageUsageFlags usage,
  vk::MemoryPropertyFlags properties,
  uint32_t mip_levels,
  vk::SampleCountFlagBits num_samples
) {
  auto image_info = vk::ImageCreateInfo()
                      .setImageType(vk::ImageType::e2D)
                      .setFormat(format)
                      .setExtent({ width, height, 1 })
                      .setArrayLayers(1)
                      .setTiling(tiling)
                      .setUsage(usage)
                      .setSharingMode(vk::SharingMode::eExclusive)
                      .setMipLevels(mip_levels)
                      .setSamples(num_samples);

  VK_ASSIGN_OR_RETURN(auto image, this->device.createImage(image_info));
  auto mem_requirements = image.getMemoryRequirements();

  ASSIGN_OR_RETURN(
    auto mem_type_index,
    this->find_memory_type(mem_requirements.memoryTypeBits, properties)
  );

  auto memory_info = vk::MemoryAllocateInfo()
                       .setAllocationSize(mem_requirements.size)
                       .setMemoryTypeIndex(mem_type_index);

  VK_ASSIGN_OR_RETURN(
    auto image_memory,
    this->device.allocateMemory(memory_info)
  );

  image.bindMemory(image_memory, 0);

  return Image { .image = std::move(image), .memory = std::move(image_memory) };
}

absl::StatusOr<vk::raii::CommandBuffer> Renderer::begin_single_time_commands() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(1);

  VK_ASSIGN_OR_RETURN(
    auto command_buffers,
    this->device.allocateCommandBuffers(alloc_info)
  );

  auto command_buffer = std::move(command_buffers.front());

  auto begin_info = vk::CommandBufferBeginInfo().setFlags(
    vk::CommandBufferUsageFlagBits::eOneTimeSubmit
  );

  command_buffer.begin(begin_info);

  return command_buffer;
}

void Renderer::end_single_time_commands(
  vk::raii::CommandBuffer&& command_buffer
) {
  command_buffer.end();

  auto submit_info =
    vk::SubmitInfo().setCommandBufferCount(1).setPCommandBuffers(
      &*command_buffer
    );
  this->queue.submit(submit_info, nullptr);
  this->queue.waitIdle();
}

absl::Status Renderer::copy_buffer_to_image(
  vk::raii::CommandBuffer& command_buffer,
  vk::raii::Buffer& buffer,
  vk::raii::Image& image,
  uint32_t width,
  uint32_t height
) {
  auto region = vk::BufferImageCopy()
                  .setBufferOffset(0)
                  .setBufferRowLength(0)
                  .setBufferImageHeight(0)
                  .setImageSubresource(
                    vk::ImageSubresourceLayers()
                      .setAspectMask(vk::ImageAspectFlagBits::eColor)
                      .setMipLevel(0)
                      .setBaseArrayLayer(0)
                      .setLayerCount(1)
                  )
                  .setImageOffset({ 0, 0, 0 })
                  .setImageExtent({ width, height, 1 });
  command_buffer.copyBufferToImage(
    buffer,
    image,
    vk::ImageLayout::eTransferDstOptimal,
    region
  );

  return absl::OkStatus();
}

absl::Status Renderer::create_texture_image_view() {
  ASSIGN_OR_RETURN(
    this->texture_image_view,
    this->create_image_view(
      this->texture_image.image,
      vk::Format::eR8G8B8A8Srgb,
      vk::ImageAspectFlagBits::eColor,
      this->mip_levels
    )
  );
  return absl::OkStatus();
}

absl::StatusOr<vk::raii::ImageView> Renderer::create_image_view(
  vk::Image const& image,
  vk::Format format,
  vk::ImageAspectFlags aspect_flags,
  uint32_t mip_levels
) {
  auto image_view_create_info =
    vk::ImageViewCreateInfo()
      .setImage(image)
      .setViewType(vk::ImageViewType::e2D)
      .setFormat(format)
      .setSubresourceRange({ aspect_flags, 0, mip_levels, 0, 1 });
  VK_ASSIGN_OR_RETURN(
    auto image_view,
    this->device.createImageView(image_view_create_info)
  );
  return image_view;
}

absl::Status Renderer::create_texture_sampler() {
  auto properties = this->physical_device.getProperties();
  auto sampler_info =
    vk::SamplerCreateInfo()
      .setMagFilter(vk::Filter::eLinear)
      .setMinFilter(vk::Filter::eLinear)
      .setMipmapMode(vk::SamplerMipmapMode::eLinear)
      .setAddressModeU(vk::SamplerAddressMode::eRepeat)
      .setAddressModeV(vk::SamplerAddressMode::eRepeat)
      .setAddressModeW(vk::SamplerAddressMode::eRepeat)
      .setMipLodBias(0.0f)
      .setAnisotropyEnable(vk::True)
      .setMaxAnisotropy(properties.limits.maxSamplerAnisotropy)
      .setCompareEnable(vk::False)
      .setCompareOp(vk::CompareOp::eAlways)
      .setMinLod(0.0f)
      .setMaxLod(vk::LodClampNone);
  VK_ASSIGN_OR_RETURN(
    this->texture_sampler,
    this->device.createSampler(sampler_info)
  );
  return absl::OkStatus();
}

absl::Status Renderer::create_depth_resources() {
  auto depth_format = vk::Format::eD32Sfloat;
  ASSIGN_OR_RETURN(
    this->depth_image,
    this->create_image(
      this->swap_chain_extent.width,
      this->swap_chain_extent.height,
      depth_format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eDepthStencilAttachment,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      this->mip_levels,
      this->msaa_samples
    )
  );
  ASSIGN_OR_RETURN(
    this->depth_image_view,
    this->create_image_view(
      this->depth_image.image,
      depth_format,
      vk::ImageAspectFlagBits::eDepth,
      this->mip_levels
    )
  );

  return absl::OkStatus();
}

absl::Status Renderer::load_model() {
  static absl::flat_hash_map<Vertex, uint32_t> unique_vertices;

  Model model;
  RETURN_IF_ERROR(model.load("models/viking_room.obj"));
  for (const auto& shape : model.shapes) {
    for (const auto& index : shape.mesh.indices) {
      Vertex vertex {};

      auto& attrib = model.attrib;

      vertex.pos = { attrib.vertices[3 * index.vertex_index + 0],
                     attrib.vertices[3 * index.vertex_index + 1],
                     attrib.vertices[3 * index.vertex_index + 2] };

      vertex.tex_coord = { attrib.texcoords[2 * index.texcoord_index + 0],
                           1.0f
                             - attrib.texcoords[2 * index.texcoord_index + 1] };

      vertex.color = { 1.0f, 1.0f, 1.0f };

      if (unique_vertices.contains(vertex)) {
        auto index = unique_vertices[vertex];
        indices.push_back(index);
      } else {
        auto index = vertices.size();
        vertices.push_back(vertex);
        unique_vertices[vertex] = index;
        indices.push_back(index);
      }
    }
  }
  return absl::OkStatus();
}

absl::Status Renderer::generate_mipmaps(
  vk::raii::Image& image,
  vk::Format image_format,
  int32_t tex_width,
  int32_t tex_height,
  uint32_t mip_levels
) {
  vk::FormatProperties format_properties =
    this->physical_device.getFormatProperties(image_format);

  if (!(format_properties.optimalTilingFeatures
        & vk::FormatFeatureFlagBits::eSampledImageFilterLinear)) {
    return absl::InternalError(
      "texture image format does not support linear blitting!"
    );
  }

  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());

  vk::ImageMemoryBarrier barrier(
    vk::AccessFlagBits::eTransferWrite,
    vk::AccessFlagBits::eTransferRead,
    vk::ImageLayout::eTransferDstOptimal,
    vk::ImageLayout::eTransferSrcOptimal,
    vk::QueueFamilyIgnored,
    vk::QueueFamilyIgnored,
    image
  );
  barrier.subresourceRange.aspectMask = vk::ImageAspectFlagBits::eColor;
  barrier.subresourceRange.baseArrayLayer = 0;
  barrier.subresourceRange.layerCount = 1;
  barrier.subresourceRange.levelCount = 1;

  int32_t mip_width = tex_width;
  int32_t mip_height = tex_height;

  for (uint32_t i = 1; i < mip_levels; i++) {
    barrier.subresourceRange.baseMipLevel = i - 1;
    barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
    barrier.newLayout = vk::ImageLayout::eTransferSrcOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
    barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;

    command_buffer.pipelineBarrier(
      vk::PipelineStageFlagBits::eTransfer,
      vk::PipelineStageFlagBits::eTransfer,
      {},
      {},
      {},
      barrier
    );

    vk::ArrayWrapper1D<vk::Offset3D, 2> offsets, dst_offsets;
    offsets[0] = vk::Offset3D(0, 0, 0);
    offsets[1] = vk::Offset3D(mip_width, mip_height, 1);
    dst_offsets[0] = vk::Offset3D(0, 0, 0);
    dst_offsets[1] = vk::Offset3D(
      mip_width > 1 ? mip_width / 2 : 1,
      mip_height > 1 ? mip_height / 2 : 1,
      1
    );
    vk::ImageBlit blit = { {}, offsets, {}, dst_offsets };
    blit.srcSubresource =
      vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, i - 1, 0, 1);
    blit.dstSubresource =
      vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, i, 0, 1);

    command_buffer.blitImage(
      image,
      vk::ImageLayout::eTransferSrcOptimal,
      image,
      vk::ImageLayout::eTransferDstOptimal,
      { blit },
      vk::Filter::eLinear
    );

    barrier.oldLayout = vk::ImageLayout::eTransferSrcOptimal;
    barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
    barrier.srcAccessMask = vk::AccessFlagBits::eTransferRead;
    barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

    command_buffer.pipelineBarrier(
      vk::PipelineStageFlagBits::eTransfer,
      vk::PipelineStageFlagBits::eFragmentShader,
      {},
      {},
      {},
      barrier
    );

    if (mip_width > 1)
      mip_width /= 2;
    if (mip_height > 1)
      mip_height /= 2;
  }

  barrier.subresourceRange.baseMipLevel = mip_levels - 1;
  barrier.oldLayout = vk::ImageLayout::eTransferDstOptimal;
  barrier.newLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
  barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
  barrier.dstAccessMask = vk::AccessFlagBits::eShaderRead;

  command_buffer.pipelineBarrier(
    vk::PipelineStageFlagBits::eTransfer,
    vk::PipelineStageFlagBits::eFragmentShader,
    {},
    {},
    {},
    barrier
  );

  this->end_single_time_commands(std::move(command_buffer));

  return absl::OkStatus();
}

vk::SampleCountFlagBits Renderer::get_max_usable_sample_count() {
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

absl::Status Renderer::create_color_resources() {
  vk::Format color_format = this->swap_chain_surface_format.format;

  ASSIGN_OR_RETURN(
    this->color_image,
    this->create_image(
      this->swap_chain_extent.width,
      this->swap_chain_extent.height,
      color_format,
      vk::ImageTiling::eOptimal,
      vk::ImageUsageFlagBits::eTransientAttachment
        | vk::ImageUsageFlagBits::eColorAttachment,
      vk::MemoryPropertyFlagBits::eDeviceLocal,
      1,
      this->msaa_samples
    )
  );
  ASSIGN_OR_RETURN(
    this->color_image_view,
    this->create_image_view(
      this->color_image.image,
      color_format,
      vk::ImageAspectFlagBits::eColor,
      1
    )
  );

  return absl::OkStatus();
}
} // namespace hierro
