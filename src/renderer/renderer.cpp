#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp" // IWYU pragma: keep

namespace hierro {

absl::StatusOr<std::unique_ptr<Renderer>> Renderer::init(Window* window) {
  auto renderer = std::make_unique<Renderer>();
  renderer->window = window;
  RETURN_IF_ERROR(renderer->init());
  return renderer;
}

absl::Status Renderer::init() {
  ASSIGN_OR_RETURN(this->instance, Instance::init(this));
  ASSIGN_OR_RETURN(
    this->surface,
    this->window->create_surface(this->instance->instance)
  );
  ASSIGN_OR_RETURN(this->device, Device::init(this));
  ASSIGN_OR_RETURN(this->allocator, Allocator::init(this));
  ASSIGN_OR_RETURN(this->descriptor_heap, DescriptorHeap::init(this));
  ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(this));
  this->render_graph = RenderGraph::init(this);
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_sync_objects());

  return absl::OkStatus();
}

absl::StatusOr<vk::raii::ShaderModule>
Renderer::create_shader_module(const std::vector<char>& code) {
  auto create_info =
    vk::ShaderModuleCreateInfo()
      .setCodeSize(code.size() * sizeof(char))
      .setPCode(reinterpret_cast<const uint32_t*>(code.data()));
  VK_ASSIGN_OR_RETURN(
    auto shader_module,
    this->device->device.createShaderModule(create_info)
  );
  return shader_module;
}

absl::Status Renderer::draw_frame() {
  auto fence_result = this->device->device.waitForFences(
    *this->in_flight_fences[this->frame_index],
    vk::True,
    UINT64_MAX
  );
  if (fence_result != vk::Result::eSuccess) {
    return absl::InternalError("failed to wait for fence!");
  }

  auto [result, image_index] = this->swapchain->swapchain.acquireNextImage(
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

  this->device->device.resetFences(*this->in_flight_fences[this->frame_index]);

  auto& command_buffer = this->command_buffers[this->frame_index];

  auto ctx = Context();
  ctx.set_image("swapchain", this->swapchain->images[image_index].get());

  RETURN_IF_ERROR(this->render_graph->compile());
  RETURN_IF_ERROR(this->render_graph->execute(command_buffer, &ctx));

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

  this->device->queue.submit(
    submit_info,
    *this->in_flight_fences[this->frame_index]
  );

  auto present_info =
    vk::PresentInfoKHR()
      .setWaitSemaphoreCount(1)
      .setWaitSemaphores(*this->render_finished_semaphores[image_index])
      .setSwapchainCount(1)
      .setSwapchains(*this->swapchain->swapchain)
      .setPImageIndices(&image_index);

  result = this->device->queue.presentKHR(present_info);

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

Renderer::~Renderer() {
  this->device->device.waitIdle();
  this->swapchain.reset();
}

absl::Status Renderer::recreate_swap_chain() {
  auto _ = this->window->get_frame_buffer_size();
  this->device->device.waitIdle();
  this->swapchain = nullptr;
  ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(this));
  //TODO: recreate color and depth resource
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_vertex_buffer(std::vector<Vertex> vertices) {
  vk::DeviceSize buffer_size = sizeof(vertices[0]) * vertices.size();
  ASSIGN_OR_RETURN(
    auto staging_buffer,
    Buffer::init(
      this,
      vk::BufferCreateInfo()
        .setSize(buffer_size)
        .setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  staging_buffer->write(vertices.data(), buffer_size);

  ASSIGN_OR_RETURN(
    auto vertex_buffer,
    Buffer::init(
      this,
      vk::BufferCreateInfo()
        .setSize(buffer_size)
        .setUsage(
          vk::BufferUsageFlagBits::eVertexBuffer
          | vk::BufferUsageFlagBits::eTransferDst
        )
    )
  );

  RETURN_IF_ERROR(this->copy_buffer(
    staging_buffer->buffer,
    vertex_buffer->buffer,
    buffer_size
  ));

  return vertex_buffer;
}

absl::Status Renderer::copy_buffer(
  vk::Buffer src_buffer,
  vk::Buffer dst_buffer,
  vk::DeviceSize size
) {
  ASSIGN_OR_RETURN(
    auto command_copy_buffer,
    this->begin_single_time_commands()
  );

  command_copy_buffer.copyBuffer(
    src_buffer,
    dst_buffer,
    vk::BufferCopy().setSrcOffset(0).setDstOffset(0).setSize(size)
  );

  this->end_single_time_commands(std::move(command_copy_buffer));

  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_index_buffer(std::vector<uint16_t> indices) {
  vk::DeviceSize buffer_size = sizeof(uint16_t) * indices.size();
  ASSIGN_OR_RETURN(
    auto staging_buffer,
    Buffer::init(
      this,
      vk::BufferCreateInfo()
        .setSize(buffer_size)
        .setUsage(vk::BufferUsageFlagBits::eTransferSrc)
    )
  );
  staging_buffer->write(indices.data(), buffer_size);

  ASSIGN_OR_RETURN(
    auto index_buffer,
    Buffer::init(
      this,
      vk::BufferCreateInfo()
        .setSize(buffer_size)
        .setUsage(
          vk::BufferUsageFlagBits::eIndexBuffer
          | vk::BufferUsageFlagBits::eTransferDst
        )
    )
  );

  RETURN_IF_ERROR(
    this->copy_buffer(staging_buffer->buffer, index_buffer->buffer, buffer_size)
  );

  return index_buffer;
}

absl::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_uniform_buffer(uint size) {
  ASSIGN_OR_RETURN(
    auto buffer,
    Buffer::init(
      this,
      vk::BufferCreateInfo().setSize(size).setUsage(
        vk::BufferUsageFlagBits::eUniformBuffer
        | vk::BufferUsageFlagBits::eShaderDeviceAddress
      )
    )
  );
  return buffer;
}

absl::StatusOr<vk::raii::CommandBuffer> Renderer::begin_single_time_commands() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(1);

  VK_ASSIGN_OR_RETURN(
    auto command_buffers,
    this->device->device.allocateCommandBuffers(alloc_info)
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
  this->device->queue.submit(submit_info, nullptr);
  this->device->queue.waitIdle();
}

absl::Status Renderer::copy_buffer_to_image(
  vk::Buffer buffer,
  vk::Image image,
  uint32_t width,
  uint32_t height
) {
  ASSIGN_OR_RETURN(auto command_buffer, this->begin_single_time_commands());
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
    vk::ImageLayout::eGeneral,
    region
  );
  this->end_single_time_commands(std::move(command_buffer));

  return absl::OkStatus();
}

absl::Status Renderer::generate_mipmaps(
  vk::Image image,
  vk::Format image_format,
  int32_t tex_width,
  int32_t tex_height,
  uint32_t mip_levels
) {
  vk::FormatProperties format_properties =
    this->device->physical_device.getFormatProperties(image_format);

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
    vk::ImageLayout::eGeneral,
    vk::ImageLayout::eGeneral,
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
    barrier.oldLayout = vk::ImageLayout::eGeneral;
    barrier.newLayout = vk::ImageLayout::eGeneral;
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
      vk::ImageLayout::eGeneral,
      image,
      vk::ImageLayout::eGeneral,
      { blit },
      vk::Filter::eLinear
    );

    barrier.oldLayout = vk::ImageLayout::eGeneral;
    barrier.newLayout = vk::ImageLayout::eGeneral;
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
  barrier.oldLayout = vk::ImageLayout::eGeneral;
  barrier.newLayout = vk::ImageLayout::eGeneral;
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

absl::Status Renderer::create_command_pool() {
  auto pool_info =
    vk::CommandPoolCreateInfo()
      .setFlags(vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
      .setQueueFamilyIndex(this->device->queue_index);
  VK_ASSIGN_OR_RETURN(
    this->command_pool,
    this->device->device.createCommandPool(pool_info)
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
    this->device->device.allocateCommandBuffers(alloc_info)
  );

  this->command_buffers = std::move(command_buffers);
  return absl::OkStatus();
}

absl::Status Renderer::create_sync_objects() {
  for (size_t i = 0; i < this->swapchain->images.size(); i++) {
    VK_ASSIGN_OR_RETURN(
      auto render_finished_semaphore,
      this->device->device.createSemaphore({})
    );
    this->render_finished_semaphores.emplace_back(
      std::move(render_finished_semaphore)
    );
  }

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    VK_ASSIGN_OR_RETURN(
      auto present_complete_semaphore,
      this->device->device.createSemaphore({})
    );

    this->present_complete_semaphores.emplace_back(
      std::move(present_complete_semaphore)
    );

    VK_ASSIGN_OR_RETURN(
      auto in_flight_fence,
      this->device->device.createFence(
        vk::FenceCreateInfo().setFlags(vk::FenceCreateFlagBits::eSignaled)
      )
    );

    this->in_flight_fences.emplace_back(std::move(in_flight_fence));
  }
  return absl::OkStatus();
}

} // namespace hierro
