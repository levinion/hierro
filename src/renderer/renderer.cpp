#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include "hierro/status.hpp" // IWYU pragma: keep
#include <spdlog/spdlog.h>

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
  this->msaa_samples = from_vk(this->device->get_msaa_samples());
  ASSIGN_OR_RETURN(this->allocator, Allocator::init(this));
  ASSIGN_OR_RETURN(this->descriptor_heap, DescriptorHeap::init(this));
  ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(this));
  this->render_graph = RenderGraph::init(this);
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    ASSIGN_OR_RETURN(
      auto tb,
      Buffer::init(
        this,
        vk::BufferCreateInfo()
          .setSize(4 * 1024 * 1024)
          .setUsage(
            vk::BufferUsageFlagBits::eUniformBuffer
            | vk::BufferUsageFlagBits::eShaderDeviceAddress
            | vk::BufferUsageFlagBits::eTransferSrc
          )
      )
    );
    this->transient_buffers.emplace_back(std::move(tb));
    this->transient_offsets.push_back(0);
  }
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_sync_objects());

  return absl::OkStatus();
}

absl::StatusOr<vk::raii::ShaderModule>
Renderer::create_shader_module(const std::vector<char>& code) {
  if (code.empty()) {
    return absl::InternalError("empty shader code");
  }
  if (code.size() % 4 != 0) {
    return absl::InternalError(
      "shader code size not multiple of 4: " + std::to_string(code.size())
    );
  }
  auto create_info =
    vk::ShaderModuleCreateInfo()
      .setCodeSize(code.size())
      .setPCode(reinterpret_cast<const uint32_t*>(code.data()));
  VK_ASSIGN_OR_RETURN(
    auto shader_module,
    this->device->device.createShaderModule(create_info)
  );
  return shader_module;
}

absl::StatusOr<Pipeline*>
Renderer::create_pipeline(PipelineDesc desc) {
  PipelineKey key { desc.shader,
                    desc.color_formats,
                    desc.depth_format,
                    desc.samples };
  if (auto it = this->pipelines.find(key); it != this->pipelines.end()) {
    return it->second.get();
  }
  ASSIGN_OR_RETURN(auto p, Pipeline::create(this, std::move(desc)));
  Pipeline* raw = p.get();
  this->pipelines.emplace(std::move(key), std::move(p));
  return raw;
}

GpuAddress
Renderer::alloc_transient(const void* data, size_t size, size_t align) {
  if (this->transient_buffers.empty()) {
    spdlog::error("alloc_transient: no transient buffers");
    return 0;
  }
  if (size == 0 || data == nullptr) {
    return 0;
  }
  if (align == 0) {
    align = 1;
  }
  auto& buf = this->transient_buffers[this->frame_index];
  size_t& off = this->transient_offsets[this->frame_index];
  size_t aligned = (off + align - 1) & ~(align - 1);
  if (aligned + size > buf->get_size()) {
    spdlog::error(
      "alloc_transient: frame {} overflow (need {} + {}, limit {})",
      this->frame_index,
      aligned,
      size,
      buf->get_size()
    );
    return 0;
  }
  memcpy(buf->get_mapped_data() + aligned, data, size);
  GpuAddress base = buf->get_address();
  off = aligned + size;
  return base + aligned;
}

uint32_t Renderer::get_sampler_linear_clamp() {
  if (this->sampler_linear_clamp != UINT32_MAX) {
    return this->sampler_linear_clamp;
  }
  vk::SamplerCreateInfo info =
    vk::SamplerCreateInfo()
      .setMagFilter(vk::Filter::eLinear)
      .setMinFilter(vk::Filter::eLinear)
      .setMipmapMode(vk::SamplerMipmapMode::eLinear)
      .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
      .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
      .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
      .setMaxLod(vk::LodClampNone);
  this->sampler_linear_clamp = this->descriptor_heap->alloc_sampler(info);
  return this->sampler_linear_clamp;
}

static void log_device_fault(vk::raii::Device& device) {
  auto proc = (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(
    *device,
    "vkGetDeviceFaultInfoEXT"
  );
  if (!proc) {
    spdlog::error("[FAULT] vkGetDeviceFaultInfoEXT proc NOT available");
    return;
  }
  VkDeviceFaultCountsEXT counts {};
  counts.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
  VkResult fr = proc(*device, &counts, nullptr);
  spdlog::error(
    "[FAULT] device lost, query={}, addr={}, vendor={}, bin={}",
    (int)fr,
    counts.addressInfoCount,
    counts.vendorInfoCount,
    (size_t)counts.vendorBinarySize
  );
  if (fr != VK_SUCCESS) {
    return;
  }
  std::vector<VkDeviceFaultAddressInfoEXT> addrInfos(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendorInfos(counts.vendorInfoCount);
  std::vector<uint8_t> vendorBin(counts.vendorBinarySize);
  VkDeviceFaultInfoEXT info {};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
  info.pAddressInfos = addrInfos.data();
  info.pVendorInfos = vendorInfos.data();
  info.pVendorBinaryData = vendorBin.data();
  VkResult fr2 = proc(*device, &counts, &info);
  spdlog::error(
    "[FAULT] detail={}, desc={}",
    (int)fr2,
    info.description[0] ? info.description : "<null>"
  );
  for (auto& a : addrInfos) {
    spdlog::error(
      "[FAULT] addr type={}, addr=0x{:x}, prec={}",
      (int)a.addressType,
      (uint64_t)a.reportedAddress,
      (size_t)a.addressPrecision
    );
  }
  for (auto& v : vendorInfos) {
    spdlog::error(
      "[FAULT] vendor desc={}, code={}, data=0x{:x}",
      v.description[0] ? v.description : "<null>",
      v.vendorFaultCode,
      (uint64_t)v.vendorFaultData
    );
  }
}

absl::Status Renderer::draw_frame() {
  if (this->framebuffer_resized) {
    this->framebuffer_resized = false;
    RETURN_IF_ERROR(this->recreate_swap_chain());
  }
  this->frame_counter++;
  // Use C API to avoid vk::raii assert on device lost in Debug
  VkFence fence = *this->in_flight_fences[this->frame_index];
  VkResult fenceRes =
    vkWaitForFences(*this->device->device, 1, &fence, VK_TRUE, UINT64_MAX);
  if (fenceRes != VK_SUCCESS) {
    if (fenceRes == VK_ERROR_DEVICE_LOST) {
      log_device_fault(this->device->device);
    }
    return absl::InternalError(
      "failed to wait for fence: " + std::to_string((int)fenceRes)
      + " ("
      + std::string(fenceRes == VK_ERROR_DEVICE_LOST ? "DEVICE_LOST" : "other")
      + ")"
    );
  }
  // this frame's transient arena is now GPU-idle, safe to reuse
  this->transient_offsets[this->frame_index] = 0;

  auto [result, image_index] = this->swapchain->swapchain.acquireNextImage(
    UINT64_MAX,
    *this->present_complete_semaphores[this->frame_index],
    nullptr
  );

  if (result == vk::Result::eErrorOutOfDateKHR) {
    RETURN_IF_ERROR(this->recreate_swap_chain());
    return absl::OkStatus();
  }
  if (
    result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR
  ) {
    return absl::InternalError(
      "failed to acquire swap chain image: " + vk::to_string(result)
    );
  }

  if (
    image_index < this->images_in_flight.size()
    && this->images_in_flight[image_index] != VK_NULL_HANDLE
  ) {
    VkResult r = vkWaitForFences(
      *this->device->device,
      1,
      &this->images_in_flight[image_index],
      VK_TRUE,
      UINT64_MAX
    );
    if (r != VK_SUCCESS) {
      if (r == VK_ERROR_DEVICE_LOST) {
        log_device_fault(this->device->device);
      }
      return absl::InternalError(
        "failed to wait for image fence: " + std::to_string((int)r)
      );
    }
  }

  this->device->device.resetFences(*this->in_flight_fences[this->frame_index]);

  auto& command_buffer = this->command_buffers[this->frame_index];

  RETURN_IF_ERROR(this->render_graph->compile());
  RETURN_IF_ERROR(this->render_graph->execute(
    command_buffer,
    this->swapchain->images[image_index].get()
  ));

  vk::PipelineStageFlags wait_dst_stage_mask =
    vk::PipelineStageFlagBits::eColorAttachmentOutput;
  auto submit_info =
    vk::SubmitInfo()
      .setWaitSemaphoreCount(1)
      .setWaitSemaphores(*this->present_complete_semaphores[this->frame_index])
      .setWaitDstStageMask(wait_dst_stage_mask)
      .setCommandBuffers(*this->command_buffers[this->frame_index])
      .setSignalSemaphoreCount(1)
      .setSignalSemaphores(*this->render_finished_semaphores[this->frame_index]);

  this->device->queue.submit(
    submit_info,
    *this->in_flight_fences[this->frame_index]
  );
  if (image_index < this->images_in_flight.size()) {
    this->images_in_flight[image_index] =
      *this->in_flight_fences[this->frame_index];
  }

  auto present_info =
    vk::PresentInfoKHR()
      .setWaitSemaphoreCount(1)
      .setWaitSemaphores(*this->render_finished_semaphores[this->frame_index])
      .setSwapchainCount(1)
      .setSwapchains(*this->swapchain->swapchain)
      .setPImageIndices(&image_index);

  result = this->device->queue.presentKHR(present_info);

  if (
    result == vk::Result::eSuboptimalKHR
    || result == vk::Result::eErrorOutOfDateKHR || this->framebuffer_resized
  ) {
    this->framebuffer_resized = false;
    RETURN_IF_ERROR(this->recreate_swap_chain());
  } else if (result != vk::Result::eSuccess) {
    return absl::InternalError(
      "failed to present: " + vk::to_string(result)
    );
  }

  this->frame_index = (this->frame_index + 1) % MAX_FRAMES_IN_FLIGHT;

  return absl::OkStatus();
}

Renderer::~Renderer() {
  this->device->device.waitIdle();
  this->swapchain.reset();
}

absl::Status Renderer::recreate_swap_chain() {
  this->device->device.waitIdle();
  this->swapchain = nullptr;
  this->render_graph->reset_swapchain_states();
  this->render_finished_semaphores.clear();
  this->present_complete_semaphores.clear();
  this->in_flight_fences.clear();
  this->images_in_flight.clear();
  this->command_buffers.clear();
  ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(this));
  RETURN_IF_ERROR(this->create_sync_objects());
  RETURN_IF_ERROR(this->create_command_buffers());
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<Buffer>>
Renderer::create_vertex_buffer(std::vector<Vertex> vertices) {
  if (vertices.empty()) {
    return absl::InvalidArgumentError("create_vertex_buffer: empty vertices");
  }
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
          vk::BufferUsageFlagBits::eStorageBuffer
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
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
Renderer::create_index_buffer(std::vector<uint32_t> indices) {
  if (indices.empty()) {
    return absl::InvalidArgumentError("create_index_buffer: empty indices");
  }
  vk::DeviceSize buffer_size = sizeof(uint32_t) * indices.size();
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
          vk::BufferUsageFlagBits::eStorageBuffer
          | vk::BufferUsageFlagBits::eShaderDeviceAddress
          | vk::BufferUsageFlagBits::eTransferDst
        )
    )
  );

  RETURN_IF_ERROR(
    this->copy_buffer(staging_buffer->buffer, index_buffer->buffer, buffer_size)
  );

  return index_buffer;
}

absl::StatusOr<Geometry> Renderer::create_geometry(
  std::pair<std::vector<Vertex>, std::vector<uint32_t>> parsed
) {
  auto& [vertices, indices] = parsed;
  uint32_t vertex_count = vertices.size();
  uint32_t index_count = indices.size();
  ASSIGN_OR_RETURN(
    auto vb,
    this->create_vertex_buffer(std::move(vertices))
  );
  ASSIGN_OR_RETURN(auto ib, this->create_index_buffer(std::move(indices)));
  Geometry g;
  g.vertex_buffer = std::move(vb);
  g.index_buffer = std::move(ib);
  g.vertex_count = vertex_count;
  g.index_count = index_count;
  return g;
}

absl::StatusOr<Pipeline*>
Renderer::create_pipeline(Pass& pass, const std::string& shader) {
  if (pass.image_writes.empty() && pass.image_reads.empty()) {
    return absl::InvalidArgumentError(
      "create_pipeline: pass '" + pass.name
      + "' has no attachments yet, call after write()/read()"
    );
  }
  std::vector<Format> colors;
  Format depth = Format::eUndefined;
  auto* g = this->render_graph.get();
  for (auto id : pass.image_writes) {
    if (id == SWAPCHAIN_ID) {
      if (colors.empty()) {
        colors.push_back(from_vk(this->swapchain->surface_format.format));
      }
      continue;
    }
    auto it = g->image_infos.find(id);
    if (it == g->image_infos.end()) {
      continue;
    }
    if (is_depth_vk_format(it->second.format)) {
      depth = from_vk(it->second.format);
    } else {
      colors.push_back(from_vk(it->second.format));
    }
  }
  if (colors.empty() && depth == Format::eUndefined) {
    colors.push_back(from_vk(this->swapchain->surface_format.format));
  }
  vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;
  for (auto id : pass.image_writes) {
    if (id == SWAPCHAIN_ID) {
      continue;
    }
    auto it = g->image_infos.find(id);
    if (it != g->image_infos.end() && (int)it->second.samples > (int)samples) {
      samples = it->second.samples;
    }
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.color_formats = std::move(colors);
  desc.depth_format = depth;
  desc.samples = from_vk(samples);
  ASSIGN_OR_RETURN(auto* pipe, this->create_pipeline(std::move(desc)));
  pass.pipeline = pipe;
  return pipe;
}

absl::StatusOr<vk::raii::CommandBuffer> Renderer::begin_single_time_commands() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(1);

  VK_ASSIGN_OR_RETURN(
    auto cmds,
    this->device->device.allocateCommandBuffers(alloc_info)
  );

  auto command_buffer = std::move(cmds.front());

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
  command_buffer
    .copyBufferToImage(buffer, image, vk::ImageLayout::eGeneral, region);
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
    auto cmds,
    this->device->device.allocateCommandBuffers(alloc_info)
  );

  this->command_buffers = std::move(cmds);
  return absl::OkStatus();
}

absl::Status Renderer::create_sync_objects() {
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    VK_ASSIGN_OR_RETURN(
      auto present_complete_semaphore,
      this->device->device.createSemaphore({})
    );
    this->present_complete_semaphores.emplace_back(
      std::move(present_complete_semaphore)
    );
    VK_ASSIGN_OR_RETURN(
      auto render_finished_semaphore,
      this->device->device.createSemaphore({})
    );
    this->render_finished_semaphores.emplace_back(
      std::move(render_finished_semaphore)
    );
    VK_ASSIGN_OR_RETURN(
      auto in_flight_fence,
      this->device->device.createFence(
        vk::FenceCreateInfo().setFlags(vk::FenceCreateFlagBits::eSignaled)
      )
    );
    this->in_flight_fences.emplace_back(std::move(in_flight_fence));
  }
  this->images_in_flight.assign(this->swapchain->images.size(), VK_NULL_HANDLE);
  return absl::OkStatus();
}

} // namespace hierro
