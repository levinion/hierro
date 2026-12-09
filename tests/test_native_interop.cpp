#include "check.hpp"
#include "hierro/hierro.hpp"
#include "hierro/native/vulkan.hpp"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace {

struct TemporaryResources {
  vk::Device device {};
  vk::Image image {};
  vk::DeviceMemory image_memory {};
  vk::ImageView image_view {};
  vk::Semaphore semaphore {};
  vk::Buffer buffer {};
  vk::DeviceMemory buffer_memory {};
  vk::CommandPool command_pool {};
  vk::CommandBuffer command_buffer {};

  ~TemporaryResources() {
    if (!this->device) {
      return;
    }
    if (this->command_pool) {
      this->device.destroyCommandPool(this->command_pool);
    }
    if (this->buffer) {
      this->device.destroyBuffer(this->buffer);
    }
    if (this->buffer_memory) {
      this->device.freeMemory(this->buffer_memory);
    }
    if (this->semaphore) {
      this->device.destroySemaphore(this->semaphore);
    }
    if (this->image_view) {
      this->device.destroyImageView(this->image_view);
    }
    if (this->image) {
      this->device.destroyImage(this->image);
    }
    if (this->image_memory) {
      this->device.freeMemory(this->image_memory);
    }
  }
};

uint32_t find_memory_type(
  vk::PhysicalDevice physical,
  uint32_t type_bits,
  vk::MemoryPropertyFlags required
) {
  const auto properties = physical.getMemoryProperties();
  for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
    if (
      (type_bits & (1u << i)) != 0u
      && (properties.memoryTypes[i].propertyFlags & required) == required
    ) {
      return i;
    }
  }
  return UINT32_MAX;
}

hierro::Status run_native_interop() {
  hierro::native::vulkan::NativeHeadlessDesc desc;
  desc.extent = { 4, 4 };
  desc.format = hierro::Format::eB8G8R8A8Unorm;
  desc.optional_device_extensions = { vk::EXTDeviceFaultExtensionName };
  desc.physical_device_selector = [](vk::PhysicalDevice physical) {
    return !physical.getProperties().deviceName.empty();
  };
  ASSIGN_OR_RETURN(auto renderer, hierro::native::vulkan::init_headless(desc));
  const auto physical = hierro::native::vulkan::physical_device(*renderer);
  const auto device = hierro::native::vulkan::device(*renderer);
  const auto instance = hierro::native::vulkan::instance(*renderer);
  const auto queue = hierro::native::vulkan::queue(*renderer);
  test::check(
    static_cast<VkInstance>(instance) != VK_NULL_HANDLE
      && static_cast<VkDevice>(device) != VK_NULL_HANDLE
      && static_cast<VkQueue>(queue) != VK_NULL_HANDLE,
    "native headless init exposes instance, device and queue"
  );
  test::check(
    hierro::native::vulkan::has_device_extension(*renderer, "VK_HIERRO_missing_extension") == false,
    "native device extension query reports missing extensions"
  );

  TemporaryResources resources;
  resources.device = device;
  const auto extent = vk::Extent3D { 4, 4, 1 };
  resources.image =
    device
      .createImage(
        vk::ImageCreateInfo()
          .setImageType(vk::ImageType::e2D)
          .setFormat(vk::Format::eB8G8R8A8Unorm)
          .setExtent(extent)
          .setMipLevels(1)
          .setArrayLayers(1)
          .setSamples(vk::SampleCountFlagBits::e1)
          .setTiling(vk::ImageTiling::eOptimal)
          .setUsage(vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc)
          .setSharingMode(vk::SharingMode::eExclusive)
          .setInitialLayout(vk::ImageLayout::eUndefined)
      )
      .value;
  const auto image_requirements = device.getImageMemoryRequirements(resources.image);
  const auto image_memory_type = find_memory_type(
    physical,
    image_requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eDeviceLocal
  );
  if (image_memory_type == UINT32_MAX) {
    return hierro::Unsupported("no device-local memory type for external render target");
  }
  resources.image_memory = device
                             .allocateMemory(
                               vk::MemoryAllocateInfo()
                                 .setAllocationSize(image_requirements.size)
                                 .setMemoryTypeIndex(image_memory_type)
                             )
                             .value;
  if (device.bindImageMemory(resources.image, resources.image_memory, 0) != vk::Result::eSuccess) {
    return hierro::DeviceError("failed to bind external image memory");
  }
  resources.image_view = device
                           .createImageView(
                             vk::ImageViewCreateInfo()
                               .setImage(resources.image)
                               .setViewType(vk::ImageViewType::e2D)
                               .setFormat(vk::Format::eB8G8R8A8Unorm)
                               .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 })
                           )
                           .value;

  const auto timeline_info =
    vk::SemaphoreTypeCreateInfo().setSemaphoreType(vk::SemaphoreType::eTimeline).setInitialValue(0);
  resources.semaphore =
    device.createSemaphore(vk::SemaphoreCreateInfo().setPNext(&timeline_info)).value;

  const auto buffer_size = vk::DeviceSize(4 * 4 * 4);
  resources.buffer = device
                       .createBuffer(
                         vk::BufferCreateInfo()
                           .setSize(buffer_size)
                           .setUsage(vk::BufferUsageFlagBits::eTransferDst)
                           .setSharingMode(vk::SharingMode::eExclusive)
                       )
                       .value;
  const auto buffer_requirements = device.getBufferMemoryRequirements(resources.buffer);
  const auto buffer_memory_type = find_memory_type(
    physical,
    buffer_requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
  );
  if (buffer_memory_type == UINT32_MAX) {
    return hierro::Unsupported("no host-visible memory type for external readback");
  }
  resources.buffer_memory = device
                              .allocateMemory(
                                vk::MemoryAllocateInfo()
                                  .setAllocationSize(buffer_requirements.size)
                                  .setMemoryTypeIndex(buffer_memory_type)
                              )
                              .value;
  if (
    device.bindBufferMemory(resources.buffer, resources.buffer_memory, 0) != vk::Result::eSuccess
  ) {
    return hierro::DeviceError("failed to bind external buffer memory");
  }

  resources.command_pool =
    device
      .createCommandPool(
        vk::CommandPoolCreateInfo()
          .setFlags(vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
          .setQueueFamilyIndex(hierro::native::vulkan::queue_family_index(*renderer))
      )
      .value;
  resources.command_buffer = device
                               .allocateCommandBuffers(
                                 vk::CommandBufferAllocateInfo()
                                   .setCommandPool(resources.command_pool)
                                   .setLevel(vk::CommandBufferLevel::ePrimary)
                                   .setCommandBufferCount(1)
                               )
                               .value.front();

  auto& graph = renderer->graph();
  graph.add_pass("native_external_clear")
    .write_color(
      hierro::ColorAttachment {
        hierro::SWAPCHAIN_ID,
        hierro::LoadOp::eClear,
        { 1.f, 0.f, 0.f, 1.f },
      }
    );

  const auto signal_info = vk::SemaphoreSubmitInfo()
                             .setSemaphore(resources.semaphore)
                             .setValue(1)
                             .setStageMask(vk::PipelineStageFlagBits2::eAllCommands);
  hierro::native::vulkan::ExternalRenderTargetDesc target;
  target.image = resources.image;
  target.image_view = resources.image_view;
  target.format = vk::Format::eB8G8R8A8Unorm;
  target.extent = { 4, 4 };
  target.initial_layout = vk::ImageLayout::eUndefined;
  target.final_layout = vk::ImageLayout::eGeneral;
  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.signal_semaphores = std::span<const vk::SemaphoreSubmitInfo>(&signal_info, 1);
  sync.wait_idle = true;
  RETURN_IF_ERROR(hierro::native::vulkan::render_frame_to_external(*renderer, target, sync));

  const std::array<vk::Semaphore, 1> wait_semaphores { resources.semaphore };
  const std::array<uint64_t, 1> wait_values { 1 };
  const auto wait_info =
    vk::SemaphoreWaitInfo().setSemaphores(wait_semaphores).setValues(wait_values);
  const auto wait_result = device.waitSemaphores(wait_info, UINT64_MAX);
  test::check(wait_result == vk::Result::eSuccess, "external timeline semaphore signals");

  if (
    resources.command_buffer.begin(
      vk::CommandBufferBeginInfo().setFlags(vk::CommandBufferUsageFlagBits::eOneTimeSubmit)
    )
    != vk::Result::eSuccess
  ) {
    return hierro::DeviceError("failed to begin external readback command buffer");
  }
  const std::array<vk::ImageMemoryBarrier2, 1> image_barriers {
    vk::ImageMemoryBarrier2()
      .setSrcStageMask(vk::PipelineStageFlagBits2::eAllCommands)
      .setSrcAccessMask(vk::AccessFlagBits2::eColorAttachmentWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setDstAccessMask(vk::AccessFlagBits2::eTransferRead)
      .setOldLayout(vk::ImageLayout::eGeneral)
      .setNewLayout(vk::ImageLayout::eTransferSrcOptimal)
      .setImage(resources.image)
      .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }),
  };
  resources.command_buffer.pipelineBarrier2(
    vk::DependencyInfo().setImageMemoryBarriers(image_barriers)
  );
  resources.command_buffer.copyImageToBuffer(
    resources.image,
    vk::ImageLayout::eTransferSrcOptimal,
    resources.buffer,
    vk::BufferImageCopy()
      .setBufferOffset(0)
      .setBufferRowLength(0)
      .setBufferImageHeight(0)
      .setImageSubresource({ vk::ImageAspectFlagBits::eColor, 0, 0, 1 })
      .setImageOffset({ 0, 0, 0 })
      .setImageExtent(extent)
  );
  const std::array<vk::MemoryBarrier2, 1> memory_barriers {
    vk::MemoryBarrier2()
      .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
      .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
      .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
      .setDstAccessMask(vk::AccessFlagBits2::eHostRead),
  };
  resources.command_buffer.pipelineBarrier2(
    vk::DependencyInfo().setMemoryBarriers(memory_barriers)
  );
  if (resources.command_buffer.end() != vk::Result::eSuccess) {
    return hierro::DeviceError("failed to end external readback command buffer");
  }
  if (
    queue.submit(vk::SubmitInfo().setCommandBuffers(resources.command_buffer))
    != vk::Result::eSuccess
  ) {
    return hierro::DeviceError("failed to submit external readback");
  }
  if (queue.waitIdle() != vk::Result::eSuccess) {
    return hierro::DeviceError("failed to wait for external readback");
  }

  auto* pixels =
    static_cast<const uint8_t*>(device.mapMemory(resources.buffer_memory, 0, buffer_size).value);
  const std::array<uint8_t, 4> expected { 0, 0, 255, 255 };
  bool matches = pixels != nullptr;
  for (uint32_t i = 0; i < 16 && matches; ++i) {
    for (uint32_t channel = 0; channel < 4; ++channel) {
      matches = matches && pixels[i * 4 + channel] == expected[channel];
    }
  }
  device.unmapMemory(resources.buffer_memory);
  test::check(matches, "external render target contains the cleared color");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_native_interop());
  return test::report();
}
