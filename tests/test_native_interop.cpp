#include "check.hpp"
#include "hierro/hierro.hpp"
#include "hierro/native/vulkan.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/vulkan/resource/texture_data.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace {

constexpr uint32_t kPreRenderPattern = 0xDEADBEEFu;
constexpr uint32_t kImmediatePattern = 0xA1B2C3D4u;
constexpr uint32_t kTargetPattern = 0x5A5A5A5Au;

struct TemporaryResources {
  vk::Device device {};
  vk::Image image {};
  vk::DeviceMemory image_memory {};
  vk::ImageView image_view {};
  vk::Semaphore semaphore {};
  vk::Buffer buffer {};
  vk::DeviceMemory buffer_memory {};

  ~TemporaryResources() {
    if (!this->device) {
      return;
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

hierro::Status run_native_interop() {
  hierro::native::vulkan::NativeHeadlessDesc desc;
  desc.extent = { 4, 4 };
  desc.format = hierro::Format::eB8G8R8A8Unorm;
  desc.optional_device_extensions = { vk::EXTDeviceFaultExtensionName };
  desc.physical_device_selector = [](vk::PhysicalDevice physical) {
    return !physical.getProperties().deviceName.empty();
  };
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::native::vulkan::init_headless(desc));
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
  test::check(
    hierro::to_vk(hierro::Format::eA2B10G10R10UnormPack32)
        == vk::Format::eA2B10G10R10UnormPack32
      && hierro::from_vk(vk::Format::eA2B10G10R10UnormPack32)
        == hierro::Format::eA2B10G10R10UnormPack32,
    "A2B10G10R10 format round-trips through Vulkan"
  );
  test::check(
    hierro::to_vk(hierro::Format::eA2R10G10B10UnormPack32)
        == vk::Format::eA2R10G10B10UnormPack32
      && hierro::from_vk(vk::Format::eA2R10G10B10UnormPack32)
        == hierro::Format::eA2R10G10B10UnormPack32,
    "A2R10G10B10 format round-trips through Vulkan"
  );
  test::check(
    hierro::texture_data::texel_size(vk::Format::eA2B10G10R10UnormPack32) == 4u
      && hierro::texture_data::texel_size(vk::Format::eA2R10G10B10UnormPack32) == 4u,
    "10-bit packed formats use 4-byte texels"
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
          .setUsage(
            vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc
            | vk::ImageUsageFlagBits::eTransferDst
          )
          .setSharingMode(vk::SharingMode::eExclusive)
          .setInitialLayout(vk::ImageLayout::eUndefined)
      )
      .value;
  const auto image_requirements = device.getImageMemoryRequirements(resources.image);
  const auto image_memory_type = hierro::native::vulkan::find_memory_type(
    *renderer,
    image_requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eDeviceLocal
  );
  if (!image_memory_type) {
    return hierro::Unsupported("no device-local memory type for external render target");
  }
  resources.image_memory = device
                             .allocateMemory(
                               vk::MemoryAllocateInfo()
                                 .setAllocationSize(image_requirements.size)
                                 .setMemoryTypeIndex(*image_memory_type)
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
  const auto buffer_memory_type = hierro::native::vulkan::find_memory_type(
    *renderer,
    buffer_requirements.memoryTypeBits,
    vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent
  );
  if (!buffer_memory_type) {
    return hierro::Unsupported("no host-visible memory type for external readback");
  }
  resources.buffer_memory = device
                              .allocateMemory(
                                vk::MemoryAllocateInfo()
                                  .setAllocationSize(buffer_requirements.size)
                                  .setMemoryTypeIndex(*buffer_memory_type)
                              )
                              .value;
  if (
    device.bindBufferMemory(resources.buffer, resources.buffer_memory, 0) != vk::Result::eSuccess
  ) {
    return hierro::DeviceError("failed to bind external buffer memory");
  }

  test::check(
    image_memory_type.has_value() && buffer_memory_type.has_value()
      && !hierro::native::vulkan::find_memory_type(
             *renderer,
             0,
             vk::MemoryPropertyFlagBits::eDeviceLocal
           )
            .has_value(),
    "native::vulkan::find_memory_type resolves physical-device memory types"
  );


  auto& graph = renderer->graph();
  auto& external_clear_pass = graph.add_pass("native_external_clear");
  const auto external_clear_pass_id = external_clear_pass.id();
  external_clear_pass
    .write_color(
      hierro::ColorAttachment {
        hierro::ImageId::swapchain(),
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
  // pre_render transitions the image Undefined -> General before the graph runs.
  target.initial_layout = vk::ImageLayout::eGeneral;
  target.final_layout = vk::ImageLayout::eGeneral;

  bool pre_render_called = false;
  hierro::native::vulkan::ExternalSyncDesc sync;
  sync.signal_semaphores = std::span<const vk::SemaphoreSubmitInfo>(&signal_info, 1);
  sync.wait_idle = true;
  sync.pre_render = [&](vk::CommandBuffer command_buffer) -> hierro::Status {
    pre_render_called = true;
    const std::array<vk::ImageMemoryBarrier2, 1> barriers {
      vk::ImageMemoryBarrier2()
        .setSrcStageMask(vk::PipelineStageFlagBits2::eTopOfPipe)
        .setSrcAccessMask(vk::AccessFlagBits2::eNone)
        .setDstStageMask(vk::PipelineStageFlagBits2::eTransfer)
        .setDstAccessMask(vk::AccessFlagBits2::eTransferWrite)
        .setOldLayout(vk::ImageLayout::eUndefined)
        .setNewLayout(vk::ImageLayout::eGeneral)
        .setImage(resources.image)
        .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }),
    };
    command_buffer.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(barriers));
    const vk::ClearColorValue green(std::array<float, 4> { 0.f, 1.f, 0.f, 1.f });
    const std::array<vk::ImageSubresourceRange, 1> ranges {
      vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1),
    };
    command_buffer.clearColorImage(
      resources.image,
      vk::ImageLayout::eGeneral,
      green,
      ranges
    );
    // The graph clears red afterwards; this write proves the callback was
    // submitted with the external frame's command buffer.
    command_buffer.fillBuffer(resources.buffer, 0, buffer_size, kPreRenderPattern);
    return hierro::Ok();
  };
  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::render_frame_to_external(*renderer, target, sync));

  const std::array<vk::Semaphore, 1> wait_semaphores { resources.semaphore };
  const std::array<uint64_t, 1> wait_values { 1 };
  const auto wait_info =
    vk::SemaphoreWaitInfo().setSemaphores(wait_semaphores).setValues(wait_values);
  const auto wait_result = device.waitSemaphores(wait_info, UINT64_MAX);
  test::check(wait_result == vk::Result::eSuccess, "external timeline semaphore signals");
  test::check(pre_render_called, "pre_render callback runs for external frames");

  auto* pre_render_words = static_cast<const uint32_t*>(
    device.mapMemory(resources.buffer_memory, 0, sizeof(uint32_t)).value
  );
  test::check(
    pre_render_words != nullptr && pre_render_words[0] == kPreRenderPattern,
    "pre_render commands are submitted with the external frame"
  );
  device.unmapMemory(resources.buffer_memory);

  std::array<uint8_t, 4 * 4 * 4> external_readback {};
  hierro::native::vulkan::ExternalImageReadbackDesc readback_desc;
  readback_desc.image = resources.image;
  readback_desc.format = vk::Format::eB8G8R8A8Unorm;
  readback_desc.region = hierro::Rect2D { 0, 0, 4, 4 };
  readback_desc.current_layout = vk::ImageLayout::eGeneral;
  readback_desc.final_layout = vk::ImageLayout::eGeneral;
  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::readback_external_image(
    *renderer,
    readback_desc,
    external_readback
  ));
  const std::array<uint8_t, 4> expected_red { 0, 0, 255, 255 };
  bool external_readback_ok = true;
  for (size_t pixel = 0; pixel < 16 && external_readback_ok; ++pixel) {
    for (size_t channel = 0; channel < 4; ++channel) {
      external_readback_ok =
        external_readback_ok && external_readback[pixel * 4 + channel] == expected_red[channel];
    }
  }
  test::check(
    external_readback_ok,
    "readback_external_image copies external image pixels accurately"
  );

  std::array<uint8_t, 24> strided_readback {};
  strided_readback.fill(0xAAu);
  hierro::native::vulkan::ExternalImageReadbackDesc strided_desc = readback_desc;
  strided_desc.region = hierro::Rect2D { 1, 1, 2, 2 };
  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::readback_external_image(
    *renderer,
    strided_desc,
    strided_readback,
    12
  ));
  bool strided_ok = true;
  for (uint32_t row = 0; row < 2; ++row) {
    for (uint32_t col = 0; col < 2; ++col) {
      for (uint32_t channel = 0; channel < 4; ++channel) {
        const size_t offset = size_t(row) * 12 + size_t(col) * 4 + channel;
        strided_ok = strided_ok && strided_readback[offset] == expected_red[channel];
      }
    }
  }
  strided_ok = strided_ok && strided_readback[8] == 0xAAu && strided_readback[9] == 0xAAu
    && strided_readback[20] == 0xAAu && strided_readback[23] == 0xAAu;
  test::check(
    strided_ok,
    "readback_external_image honors sub-regions and destination row stride"
  );
  test::check(
    hierro::native::vulkan::readback_external_image(
      *renderer,
      hierro::native::vulkan::ExternalImageReadbackDesc {
        .image = resources.image,
        .format = vk::Format::eB8G8R8A8Unorm,
        .region = hierro::Rect2D { 0, 0, 0, 4 },
      },
      {}
    )
      .has_value(),
    "readback_external_image treats zero-area regions as no-ops"
  );
  std::array<uint8_t, 4> too_small {};
  const auto undersized = hierro::native::vulkan::readback_external_image(
    *renderer,
    readback_desc,
    too_small
  );
  test::check(
    !undersized && undersized.error().code == hierro::Code::InvalidArgument,
    "readback_external_image rejects undersized destination buffers"
  );

  hierro::native::vulkan::ExternalSyncDesc failing_sync;
  failing_sync.wait_idle = true;
  failing_sync.pre_render = [](vk::CommandBuffer) -> hierro::Status {
    return hierro::Internal("intentional pre_render failure");
  };
  const auto failure =
    hierro::native::vulkan::render_frame_to_external(*renderer, target, failing_sync);
  test::check(
    !failure && failure.error().code == hierro::Code::Internal,
    "pre_render errors propagate"
  );

  hierro::native::vulkan::ExternalSyncDesc recovery_sync;
  recovery_sync.wait_idle = true;
  target.pre_render = [&](vk::CommandBuffer command_buffer) -> hierro::Status {
    command_buffer.fillBuffer(resources.buffer, 0, buffer_size, kTargetPattern);
    return hierro::Ok();
  };
  HIERRO_RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, recovery_sync)
  );
  auto* target_words = static_cast<const uint32_t*>(
    device.mapMemory(resources.buffer_memory, 0, sizeof(uint32_t)).value
  );
  test::check(
    target_words != nullptr && target_words[0] == kTargetPattern,
    "ExternalRenderTargetDesc::pre_render also records into the frame"
  );
  device.unmapMemory(resources.buffer_memory);

  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::immediate_submit(
    *renderer,
    [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      const std::array<vk::ImageMemoryBarrier2, 1> to_transfer {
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
      command_buffer.pipelineBarrier2(
        vk::DependencyInfo().setImageMemoryBarriers(to_transfer)
      );
      command_buffer.copyImageToBuffer(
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
      const std::array<vk::MemoryBarrier2, 1> to_host {
        vk::MemoryBarrier2()
          .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
          .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
          .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
          .setDstAccessMask(vk::AccessFlagBits2::eHostRead),
      };
      command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(to_host));
      const std::array<vk::ImageMemoryBarrier2, 1> to_general {
        vk::ImageMemoryBarrier2()
          .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
          .setSrcAccessMask(vk::AccessFlagBits2::eTransferRead)
          .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
          .setDstAccessMask(vk::AccessFlagBits2::eMemoryRead)
          .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
          .setNewLayout(vk::ImageLayout::eGeneral)
          .setImage(resources.image)
          .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }),
      };
      command_buffer.pipelineBarrier2(
        vk::DependencyInfo().setImageMemoryBarriers(to_general)
      );
      return hierro::Ok();
    }
  ));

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
  test::check(matches, "pre_render runs before the graph clears the external target");

  // Seed the target with magenta, then exercise an explicit eLoad on
  // the swapchain target with a sub-rect render_area: the load must be honoured
  // (not downgraded to a clear to the zero clear colour) inside the area,
  // and pixels outside it must be left untouched.
  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::immediate_submit(
    *renderer,
    [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      const vk::ClearColorValue magenta(std::array<float, 4> { 1.f, 0.f, 1.f, 1.f });
      const std::array<vk::ImageSubresourceRange, 1> ranges {
        vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1),
      };
      command_buffer.clearColorImage(resources.image, vk::ImageLayout::eGeneral, magenta, ranges);
      return hierro::Ok();
    }
  ));

  std::array<uint8_t, 64> external_pixels {};
  auto copy_external_pixels = [&]() -> hierro::Status {
    HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::immediate_submit(
      *renderer,
      [&](vk::CommandBuffer command_buffer) -> hierro::Status {
        const std::array<vk::ImageMemoryBarrier2, 1> to_transfer {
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
        command_buffer.pipelineBarrier2(
          vk::DependencyInfo().setImageMemoryBarriers(to_transfer)
        );
        command_buffer.copyImageToBuffer(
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
        const std::array<vk::MemoryBarrier2, 1> to_host {
          vk::MemoryBarrier2()
            .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
            .setSrcAccessMask(vk::AccessFlagBits2::eTransferWrite)
            .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
            .setDstAccessMask(vk::AccessFlagBits2::eHostRead),
        };
        command_buffer.pipelineBarrier2(vk::DependencyInfo().setMemoryBarriers(to_host));
        const std::array<vk::ImageMemoryBarrier2, 1> to_general {
          vk::ImageMemoryBarrier2()
            .setSrcStageMask(vk::PipelineStageFlagBits2::eTransfer)
            .setSrcAccessMask(vk::AccessFlagBits2::eTransferRead)
            .setDstStageMask(vk::PipelineStageFlagBits2::eAllCommands)
            .setDstAccessMask(vk::AccessFlagBits2::eMemoryRead)
            .setOldLayout(vk::ImageLayout::eTransferSrcOptimal)
            .setNewLayout(vk::ImageLayout::eGeneral)
            .setImage(resources.image)
            .setSubresourceRange({ vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }),
        };
        command_buffer.pipelineBarrier2(
          vk::DependencyInfo().setImageMemoryBarriers(to_general)
        );
        return hierro::Ok();
      }
    ));
    auto* mapped = static_cast<const uint8_t*>(
      device.mapMemory(resources.buffer_memory, 0, buffer_size).value
    );
    if (!mapped) {
      return hierro::DeviceError("failed to map external readback buffer");
    }
    std::memcpy(external_pixels.data(), mapped, external_pixels.size());
    device.unmapMemory(resources.buffer_memory);
    return hierro::Ok();
  };
  const auto pixel_at = [&external_pixels](uint32_t x, uint32_t y) {
    const size_t offset = (static_cast<size_t>(y) * 4 + x) * 4;
    return std::array<uint8_t, 4> {
      external_pixels[offset],
      external_pixels[offset + 1],
      external_pixels[offset + 2],
      external_pixels[offset + 3],
    };
  };
  const std::array<uint8_t, 4> magenta_bgra { 255, 0, 255, 255 };
  const std::array<uint8_t, 4> blue_bgra { 255, 0, 0, 255 };

  auto* external_pass = graph.pass(external_clear_pass_id);
  test::check(external_pass != nullptr, "external clear pass is registered");
  if (!external_pass) {
    return hierro::Internal("external clear pass is missing");
  }
  hierro::native::vulkan::ExternalSyncDesc subrect_sync;
  subrect_sync.wait_idle = true;
  target.pre_render = {};
  target.render_area = vk::Rect2D { { 1, 1 }, { 2, 2 } };

  external_pass->write_color(
    hierro::ColorAttachment { hierro::ImageId::swapchain(), hierro::LoadOp::eLoad, { 0.f, 0.f, 0.f, 0.f } }
  );
  HIERRO_RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, subrect_sync)
  );
  HIERRO_RETURN_IF_ERROR(copy_external_pixels());
  bool load_preserved = true;
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      load_preserved = load_preserved && pixel_at(x, y) == magenta_bgra;
    }
  }
  test::check(
    load_preserved,
    "eLoad on the swapchain target is honoured under a sub-rect render_area (pixels are not cleared to 0)"
  );

  external_pass->write_color(
    hierro::ColorAttachment { hierro::ImageId::swapchain(), hierro::LoadOp::eClear, { 0.f, 0.f, 1.f, 1.f } }
  );
  HIERRO_RETURN_IF_ERROR(
    hierro::native::vulkan::render_frame_to_external(*renderer, target, subrect_sync)
  );
  HIERRO_RETURN_IF_ERROR(copy_external_pixels());
  bool inside_updated = true;
  bool outside_preserved = true;
  for (uint32_t y = 0; y < 4; ++y) {
    for (uint32_t x = 0; x < 4; ++x) {
      const bool inside = x >= 1 && x < 3 && y >= 1 && y < 3;
      if (inside) {
        inside_updated = inside_updated && pixel_at(x, y) == blue_bgra;
      } else {
        outside_preserved = outside_preserved && pixel_at(x, y) == magenta_bgra;
      }
    }
  }
  test::check(inside_updated, "sub-rect render_area updates pixels inside the area");
  test::check(
    outside_preserved,
    "sub-rect render_area preserves pixels outside the area"
  );

  const auto null_record = hierro::native::vulkan::immediate_submit(*renderer, {});
  test::check(
    !null_record && null_record.error().code == hierro::Code::InvalidArgument,
    "immediate_submit rejects a null callback"
  );

  bool failing_record_called = false;
  const auto failing_record = hierro::native::vulkan::immediate_submit(
    *renderer,
    [&failing_record_called](vk::CommandBuffer) -> hierro::Status {
      failing_record_called = true;
      return hierro::Internal("intentional record failure");
    }
  );
  test::check(
    !failing_record && failing_record_called
      && failing_record.error().code == hierro::Code::Internal,
    "immediate_submit propagates record errors"
  );

  HIERRO_RETURN_IF_ERROR(hierro::native::vulkan::immediate_submit(
    *renderer,
    [&](vk::CommandBuffer command_buffer) -> hierro::Status {
      command_buffer.fillBuffer(resources.buffer, 0, buffer_size, kImmediatePattern);
      return hierro::Ok();
    }
  ));
  auto* immediate_words = static_cast<const uint32_t*>(
    device.mapMemory(resources.buffer_memory, 0, sizeof(uint32_t)).value
  );
  test::check(
    immediate_words != nullptr && immediate_words[0] == kImmediatePattern,
    "immediate_submit executes a command buffer cleanly"
  );
  device.unmapMemory(resources.buffer_memory);

  return hierro::Ok();
}

} // namespace

int suite_native_interop() {
  HIERRO_EXIT_IF_ERROR(run_native_interop());
  return 0;
}
