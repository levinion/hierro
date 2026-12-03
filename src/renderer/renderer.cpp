#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include <cstring>
#include <format>
#include <limits>
#include <spdlog/spdlog.h>
#include <string_view>

namespace hierro {

hierro::StatusOr<std::unique_ptr<Renderer>> Renderer::init(Canvas& canvas) {
  auto renderer = std::make_unique<Renderer>();
  renderer->canvas = &canvas;
  RETURN_IF_ERROR(renderer->init());
  return renderer;
}

RenderGraph& Renderer::graph() {
  return *this->render_graph;
}

ResourceManager& Renderer::resources() {
  return *this->resource_manager;
}

GpuContext& Renderer::gpu() {
  return *this->gpu_;
}

const GpuContext& Renderer::gpu() const {
  return *this->gpu_;
}

DescriptorBackend& Renderer::descriptors() {
  return *this->descriptor_backend_;
}

TransferManager& Renderer::transfer() {
  return *this->transfer_manager_;
}

bool Renderer::has_surface() const {
  return this->gpu_ && this->gpu_->has_surface();
}

hierro::Extent2D Renderer::get_extent() const {
  if (this->swapchain) {
    return { this->swapchain->extent.width, this->swapchain->extent.height };
  }
  return this->canvas->extent();
}

vk::Format Renderer::get_color_format() const {
  if (this->swapchain) {
    return this->swapchain->surface_format.format;
  }
  return this->canvas->preferred_format();
}

hierro::Status Renderer::init() {
  if (!this->canvas) {
    return hierro::NotInitialized("Renderer::init: canvas is null");
  }
  ASSIGN_OR_RETURN(this->gpu_, GpuContext::init(*this->canvas));
  this->canvas = this->gpu_->canvas;
  this->instance = this->gpu_->instance.get();
  this->device = this->gpu_->device.get();
  this->allocator = this->gpu_->allocator.get();

  ASSIGN_OR_RETURN(this->descriptor_backend_, DescriptorBackend::create(*this->gpu_));
  if (this->gpu_->has_surface() && !this->gpu_->canvas->is_minimized()) {
    ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(*this->gpu_));
  }
  this->transfer_manager_ = std::make_unique<TransferManager>(*this->gpu_);
  this->render_graph = std::make_unique<RenderGraph>(*this);
  this->resource_manager =
    ResourceManager::init(*this->gpu_, *this->transfer_manager_, *this->descriptor_backend_);

  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    ASSIGN_OR_RETURN(
      auto tb,
      Buffer::init(
        *this->gpu_,
        vk::BufferCreateInfo()
          .setSize(4 * 1024 * 1024)
          .setUsage(
            vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
            | vk::BufferUsageFlagBits::eTransferSrc
          )
      )
    );
    this->transient_buffers.emplace_back(std::move(tb));
    this->transient_offsets.push_back(0);
    this->device->set_name(
      this->transient_buffers.back()->buffer,
      "xfer:frame" + std::to_string(this->transient_buffers.size() - 1)
    );
  }
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_sync_objects());

  return hierro::Ok();
}

namespace {
  std::string pipeline_cache_key(const PipelineDesc& desc) {
    std::string key = desc.shader.string();
    key += desc.compute ? "|c|" : "|g|";
    for (auto format : desc.color_formats) {
      key += std::to_string(static_cast<uint32_t>(format));
      key += ',';
    }
    key += '|';
    key += std::to_string(static_cast<uint32_t>(desc.depth_format));
    key += '|';

    const auto& graphics = desc.graphics;
    key += std::to_string(static_cast<uint32_t>(graphics.cull_mode));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.front_face));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.polygon_mode));
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.depth_compare));
    key += ',';
    key += graphics.depth_test ? '1' : '0';
    key += graphics.depth_write ? '1' : '0';
    key += ',';
    key += std::to_string(static_cast<uint32_t>(graphics.blend));
    key += ',';
    auto append_string = [&key](const std::string& value) {
      key += std::to_string(value.size());
      key += ':';
      key += value;
      key += ';';
    };
    append_string(graphics.vertex_entry);
    append_string(graphics.fragment_entry);
    append_string(desc.compute_entry);
    return key;
  }
} // namespace

hierro::Status Renderer::upload_textures(std::span<const TextureUpload> uploads) {
  return this->transfer_manager_->upload_textures(uploads, *this->render_graph);
}

hierro::StatusOr<Geometry> Renderer::create_geometry(MeshData parsed) {
  return this->transfer_manager_->upload_geometry(std::move(parsed));
}

hierro::StatusOr<Pipeline*> Renderer::create_pipeline(PipelineDesc desc) {
  std::string key = pipeline_cache_key(desc);
  if (auto it = this->pipelines.find(key); it != this->pipelines.end()) {
    return it->second.get();
  }
  ASSIGN_OR_RETURN(
    auto p,
    Pipeline::create(
      *this->gpu_,
      *this->descriptor_backend_,
      std::move(desc),
      this->get_color_format()
    )
  );
  Pipeline* raw = p.get();
  this->pipelines.emplace(std::move(key), std::move(p));
  return raw;
}

hierro::StatusOr<Pipeline*> Renderer::create_pipeline(
  Pass& pass,
  const std::filesystem::path& shader,
  GraphicsPipelineState state
) {
  if (pass.image_writes_.empty()) {
    return hierro::InvalidArgument(
      "create_pipeline: pass '" + pass.name + "' has no write() targets"
    );
  }
  // Match attachment order in build_rendering_info(), including swapchain.
  std::vector<Format> colors;
  Format depth = Format::eUndefined;
  auto& g = this->graph();
  for (auto id : pass.image_writes_) {
    if (id == SWAPCHAIN_ID) {
      colors.push_back(from_vk(this->get_color_format()));
      continue;
    }
    auto it = g.registered_.find(id);
    if (it == g.registered_.end()) {
      continue;
    }
    if (is_depth_vk_format(it->second.info.format)) {
      depth = from_vk(it->second.info.format);
    } else {
      colors.push_back(from_vk(it->second.info.format));
    }
  }
  PipelineDesc desc;
  desc.shader = shader;
  desc.color_formats = std::move(colors);
  desc.depth_format = depth;
  desc.graphics = std::move(state);
  return this->create_pipeline(std::move(desc));
}

hierro::StatusOr<GpuAddress>
Renderer::alloc_transient(const void* data, size_t size, size_t align) {
  if (this->transient_buffers.empty()) {
    return hierro::NotInitialized("alloc_transient: no transient buffers");
  }
  if (size == 0 || data == nullptr) {
    return hierro::InvalidArgument("alloc_transient: null data or zero size");
  }
  if (align == 0) {
    align = 1;
  }
  if ((align & (align - 1)) != 0) {
    return hierro::InvalidArgument("alloc_transient: alignment must be a power of two");
  }
  auto& buf = this->transient_buffers[this->frame_index];
  size_t& off = this->transient_offsets[this->frame_index];
  if (align - 1 > std::numeric_limits<size_t>::max() - off) {
    return hierro::ResourceExhausted("alloc_transient: alignment arithmetic overflow");
  }
  size_t aligned = (off + align - 1) & ~(align - 1);
  auto mapped = buf->mapped();
  if (mapped.empty()) {
    return hierro::FailedPrecondition("alloc_transient: transient buffer is not host-visible");
  }
  if (aligned > mapped.size() || size > mapped.size() - aligned) {
    return hierro::ResourceExhausted(
      std::format(
        "alloc_transient: frame {} overflow (need {} + {}, limit {})",
        this->frame_index,
        aligned,
        size,
        mapped.size()
      )
    );
  }
  auto dest = mapped.subspan(aligned, size);
  memcpy(dest.data(), data, size);
  // Required on non-coherent memory; no-op on coherent.
  RETURN_IF_ERROR(buf->flush(aligned, size));
  GpuAddress base = buf->get_address();
  if (base > std::numeric_limits<GpuAddress>::max() - aligned) {
    return hierro::ResourceExhausted("alloc_transient: device address arithmetic overflow");
  }
  off = aligned + size;
  return base + aligned;
}

namespace {
  vk::SamplerCreateInfo sampler_create_info(Sampler::Preset preset) {
    switch (preset) {
      case Sampler::Preset::eLinearClamp:
        return vk::SamplerCreateInfo()
          .setMagFilter(vk::Filter::eLinear)
          .setMinFilter(vk::Filter::eLinear)
          .setMipmapMode(vk::SamplerMipmapMode::eLinear)
          .setAddressModeU(vk::SamplerAddressMode::eClampToEdge)
          .setAddressModeV(vk::SamplerAddressMode::eClampToEdge)
          .setAddressModeW(vk::SamplerAddressMode::eClampToEdge)
          .setMaxLod(vk::LodClampNone);
    }
    return vk::SamplerCreateInfo();
  }
} // namespace

hierro::StatusOr<uint32_t> Renderer::get_sampler(Sampler sampler) {
  uint32_t index = this->descriptor_backend_->alloc_sampler(sampler_create_info(sampler.preset()));
  if (index == UINT32_MAX) {
    return hierro::ResourceExhausted("get_sampler: descriptor slots exhausted");
  }
  return index;
}

void Renderer::push_data(vk::raii::CommandBuffer& cmd, const void* data, size_t size) {
  if (data == nullptr || size == 0 || size > 128 || (size % 4) != 0) {
    spdlog::error("Renderer::push_data: invalid push data ({} bytes)", size);
    return;
  }
  this->descriptor_backend_->push_data(cmd, data, size);
}

hierro::StatusOr<SampledImage> Renderer::sampled(ImageId id) {
  if (auto* entry = this->render_graph->find(id); entry && entry->texture) {
    ASSIGN_OR_RETURN(auto handles, entry->texture->handles());
    return SampledImage { handles.texture, handles.sampler };
  }
  ASSIGN_OR_RETURN(auto image, this->get_desc(id, false));
  ASSIGN_OR_RETURN(auto sampler, this->get_sampler(Sampler::linear_clamp()));
  return SampledImage { image, sampler };
}

hierro::StatusOr<uint32_t> Renderer::storage(ImageId id) {
  return this->get_desc(id, true);
}

hierro::Status Renderer::refresh_desc(ImageId id, const Image& image) {
  if (auto it = this->descriptors_.sampled.find(id); it != this->descriptors_.sampled.end()) {
    RETURN_IF_ERROR(this->descriptor_backend_->update_image(it->second, image));
  }
  if (auto it = this->descriptors_.storage.find(id); it != this->descriptors_.storage.end()) {
    RETURN_IF_ERROR(this->descriptor_backend_->update_storage_image(it->second, image));
  }
  return hierro::Ok();
}

hierro::StatusOr<uint32_t> Renderer::get_desc(ImageId id, bool storage) {
  auto& cache = storage ? this->descriptors_.storage : this->descriptors_.sampled;
  if (auto it = cache.find(id); it != cache.end()) {
    return it->second;
  }
  auto* img = this->render_graph->image_of(id);
  if (!img) {
    return hierro::NotFound("get_desc: " + this->render_graph->describe(id) + " not allocated");
  }
  uint32_t index = storage ? this->descriptor_backend_->alloc_storage_image(*img)
                           : this->descriptor_backend_->alloc_image(*img);
  if (index == UINT32_MAX) {
    return hierro::ResourceExhausted(
      std::string(storage ? "get_storage_image" : "get_texture") + ": descriptor slots exhausted"
    );
  }
  cache[id] = index;
  return index;
}

void Renderer::mark_unusable(std::string_view reason) {
  this->unusable_ = true;
  this->unusable_reason_ = std::string(reason);
}

hierro::Status Renderer::begin_frame(std::string_view what) {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  auto status = this->gpu_->wait_for_fence(*this->in_flight_fences[this->frame_index], what);
  if (!status) {
    this->mark_unusable(status.error().message);
    return std::unexpected(status.error());
  }
  this->transient_offsets[this->frame_index] = 0;
  return hierro::Ok();
}

hierro::Status Renderer::present_frame() {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  if (this->is_headless()) {
    return hierro::FailedPrecondition(
      "present_frame() requires a windowed renderer; "
      "use render_once() + readback() for headless/offscreen"
    );
  }
  if (this->canvas && this->canvas->is_minimized()) {
    return hierro::Ok();
  }
  const bool resized = this->canvas && this->canvas->consume_resized();
  if (!this->swapchain || resized) {
    auto status = this->recreate_swapchain();
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  }
  if (!this->swapchain) {
    return hierro::FailedPrecondition("present_frame: swapchain is unavailable");
  }
  RETURN_IF_ERROR(this->begin_frame("present_frame"));

  auto [result, image_index] = this->swapchain->swapchain.acquireNextImage(
    UINT64_MAX,
    *this->present_complete_semaphores[this->frame_index],
    nullptr
  );

  if (result == vk::Result::eErrorOutOfDateKHR) {
    auto status = this->recreate_swapchain();
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
    return hierro::Ok();
  }
  if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
    this->mark_unusable("failed to acquire swap chain image: " + vk::to_string(result));
    return hierro::DeviceError(this->unusable_reason_);
  }

  if (image_index >= this->images_in_flight.size()) {
    this->mark_unusable("acquired swapchain image index is out of range");
    return hierro::Internal(this->unusable_reason_);
  }
  if (this->images_in_flight[image_index] != VK_NULL_HANDLE) {
    auto status =
      this->gpu_->wait_for_fence(this->images_in_flight[image_index], "present_frame: image fence");
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  }

  auto& command_buffer = this->command_buffers[this->frame_index];
  auto execute_status =
    this->render_graph->execute(command_buffer, this->swapchain->images[image_index].get());
  if (!execute_status) {
    // Cannot safely reuse the acquired image/semaphore after recording fails.
    this->mark_unusable(execute_status.error().message);
    return std::unexpected(execute_status.error());
  }

  auto reset_result = this->device->device.resetFences(*this->in_flight_fences[this->frame_index]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }

  vk::PipelineStageFlags wait_dst_stage_mask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
  auto submit_info = vk::SubmitInfo()
                       .setWaitSemaphoreCount(1)
                       .setWaitSemaphores(*this->present_complete_semaphores[this->frame_index])
                       .setWaitDstStageMask(wait_dst_stage_mask)
                       .setCommandBuffers(*this->command_buffers[this->frame_index])
                       .setSignalSemaphoreCount(1)
                       .setSignalSemaphores(*this->render_finished_semaphores[image_index]);

  auto submit_result =
    this->device->queue.submit(submit_info, *this->in_flight_fences[this->frame_index]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to submit frame: " + vk::to_string(submit_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  this->images_in_flight[image_index] = *this->in_flight_fences[this->frame_index];

  auto present_info = vk::PresentInfoKHR()
                        .setWaitSemaphoreCount(1)
                        .setWaitSemaphores(*this->render_finished_semaphores[image_index])
                        .setSwapchainCount(1)
                        .setSwapchains(*this->swapchain->swapchain)
                        .setPImageIndices(&image_index);

  result = this->device->queue.presentKHR(present_info);

  const bool resized_after_present = this->canvas && this->canvas->consume_resized();
  if (
    result == vk::Result::eSuboptimalKHR || result == vk::Result::eErrorOutOfDateKHR
    || resized_after_present
  ) {
    auto status = this->recreate_swapchain();
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  } else if (result != vk::Result::eSuccess) {
    this->mark_unusable("failed to present: " + vk::to_string(result));
    return hierro::DeviceError(this->unusable_reason_);
  }

  this->frame_index = (this->frame_index + 1) % MAX_FRAMES_IN_FLIGHT;

  return hierro::Ok();
}

hierro::Status Renderer::render_once() {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  if (this->command_buffers.empty() || this->in_flight_fences.empty()) {
    return hierro::NotInitialized("render_once: renderer not initialized");
  }
  RETURN_IF_ERROR(this->begin_frame("render_once"));

  auto& command_buffer = this->command_buffers[this->frame_index];
  auto execute_status = this->render_graph->execute(command_buffer, nullptr);
  if (!execute_status) {
    // No submit or fence reset occurred; execute() rolled back graph state.
    return std::unexpected(execute_status.error());
  }

  auto reset_result = this->device->device.resetFences(*this->in_flight_fences[this->frame_index]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  auto submit_info = vk::SubmitInfo().setCommandBuffers(*this->command_buffers[this->frame_index]);
  auto submit_result =
    this->device->queue.submit(submit_info, *this->in_flight_fences[this->frame_index]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to submit frame: " + vk::to_string(submit_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  auto wait_status =
    this->gpu_->wait_for_fence(*this->in_flight_fences[this->frame_index], "render_once: submit");
  if (!wait_status) {
    this->mark_unusable(wait_status.error().message);
    return std::unexpected(wait_status.error());
  }
  this->frame_index = (this->frame_index + 1) % MAX_FRAMES_IN_FLIGHT;
  return hierro::Ok();
}

Renderer::~Renderer() {
  if (this->gpu_ && this->gpu_->device && *this->gpu_->device->device) {
    this->gpu_->device->device.waitIdle();
  }
  this->swapchain.reset();
}

hierro::Status Renderer::recreate_swapchain() {
  if (this->is_headless()) {
    return hierro::Ok();
  }
  if (this->canvas && this->canvas->is_minimized()) {
    return hierro::Ok();
  }
  // Earlier frames may still reference old resources; drain first.
  VK_RETURN_IF_ERROR(this->device->device.waitIdle());
  this->swapchain = nullptr;
  this->render_graph->reset_swapchain_states();
  this->render_finished_semaphores.clear();
  this->present_complete_semaphores.clear();
  this->in_flight_fences.clear();
  this->images_in_flight.clear();
  this->command_buffers.clear();
  ASSIGN_OR_RETURN(this->swapchain, Swapchain::init(*this->gpu_));
  RETURN_IF_ERROR(this->create_sync_objects());
  RETURN_IF_ERROR(this->create_command_buffers());
  return hierro::Ok();
}

hierro::Status Renderer::create_command_pool() {
  auto pool_info = vk::CommandPoolCreateInfo()
                     .setFlags(vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
                     .setQueueFamilyIndex(this->device->queue_index);
  VK_ASSIGN_OR_RETURN(this->command_pool, this->device->device.createCommandPool(pool_info));
  return hierro::Ok();
}

hierro::Status Renderer::create_command_buffers() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(MAX_FRAMES_IN_FLIGHT);

  VK_ASSIGN_OR_RETURN(auto cmds, this->device->device.allocateCommandBuffers(alloc_info));

  this->command_buffers = std::move(cmds);
  for (size_t i = 0; i < this->command_buffers.size(); i++) {
    this->device->set_name(*this->command_buffers[i], "cmd:frame" + std::to_string(i));
  }
  return hierro::Ok();
}

hierro::Status Renderer::create_sync_objects() {
  this->present_complete_semaphores.clear();
  this->render_finished_semaphores.clear();
  this->in_flight_fences.clear();
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    if (this->swapchain) {
      VK_ASSIGN_OR_RETURN(auto acquired, this->device->device.createSemaphore({}));
      this->present_complete_semaphores.emplace_back(std::move(acquired));
    }
    VK_ASSIGN_OR_RETURN(
      auto in_flight_fence,
      this->device->device.createFence(
        vk::FenceCreateInfo().setFlags(vk::FenceCreateFlagBits::eSignaled)
      )
    );
    this->in_flight_fences.emplace_back(std::move(in_flight_fence));
  }
  this->images_in_flight.clear();
  if (this->swapchain) {
    this->images_in_flight.assign(this->swapchain->images.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < this->swapchain->images.size(); ++i) {
      VK_ASSIGN_OR_RETURN(auto rendered, this->device->device.createSemaphore({}));
      this->render_finished_semaphores.emplace_back(std::move(rendered));
    }
  }
  return hierro::Ok();
}

hierro::Status Renderer::render_frame() {
  if (this->is_headless()) {
    return this->render_once();
  }
  return this->present_frame();
}

template<>
hierro::StatusOr<std::vector<std::vector<uint8_t>>>
Renderer::readback_all<uint8_t>(std::span<const ImageId> ids) {
  return this->transfer_manager_->readback_images<uint8_t>(ids, *this->render_graph);
}

template<>
hierro::StatusOr<std::vector<std::vector<float>>>
Renderer::readback_all<float>(std::span<const ImageId> ids) {
  return this->transfer_manager_->readback_images<float>(ids, *this->render_graph);
}

template<>
hierro::StatusOr<std::vector<uint8_t>> Renderer::readback<uint8_t>(ImageId id) {
  const ImageId ids[] = { id };
  ASSIGN_OR_RETURN(auto planes, this->readback_all<uint8_t>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

template<>
hierro::StatusOr<std::vector<float>> Renderer::readback<float>(ImageId id) {
  const ImageId ids[] = { id };
  ASSIGN_OR_RETURN(auto planes, this->readback_all<float>(std::span<const ImageId>(ids, 1)));
  return std::move(planes.front());
}

hierro::StatusOr<Snapshot> Renderer::snapshot(ImageId id) {
  ASSIGN_OR_RETURN(auto pixels, this->readback<uint8_t>(id));
  // Extent comes from the image itself: swapchain extent may differ (clamped).
  ASSIGN_OR_RETURN(auto ext, this->transfer_manager_->image_extent(*this->render_graph, id));
  if (pixels.size() != size_t(ext.width) * ext.height * 4) {
    return hierro::Internal("snapshot: pixel count doesn't match image extent");
  }
  auto* img = this->render_graph->image_of(id);
  if (!img) {
    return hierro::NotFound("snapshot: " + this->render_graph->describe(id) + " not allocated");
  }
  Snapshot snap;
  snap.pixels = std::move(pixels);
  snap.width = ext.width;
  snap.height = ext.height;
  snap.format = from_vk(img->image_view_info.format);
  return snap;
}

hierro::StatusOr<std::unique_ptr<Pipeline>>
Pipeline::create(Renderer& renderer, PipelineDesc desc) {
  return Pipeline::create(
    renderer.gpu(),
    renderer.descriptors(),
    std::move(desc),
    renderer.get_color_format()
  );
}

// ---------------------------------------------------------------------------
// Renderer-based compatibility overloads for the low-level factories.
// New code should use GpuContext / TransferManager / DescriptorBackend.
// ---------------------------------------------------------------------------

Buffer::Buffer(Renderer& renderer) : Buffer(renderer.gpu()) {}

hierro::StatusOr<std::unique_ptr<Buffer>>
Buffer::init(Renderer& renderer, vk::BufferCreateInfo info, HostAccess access) {
  return Buffer::init(renderer.gpu(), info, access);
}

hierro::StatusOr<std::unique_ptr<Buffer>>
Buffer::init_device_local(Renderer& renderer, vk::BufferCreateInfo info) {
  return Buffer::init_device_local(renderer.gpu(), info);
}

Image::Image(Renderer& renderer) : Image(renderer.gpu()) {}

hierro::StatusOr<std::unique_ptr<Image>> Image::init(Renderer& renderer, vk::ImageCreateInfo info) {
  return Image::init(renderer.gpu(), info);
}

hierro::StatusOr<std::unique_ptr<Image>>
Image::borrow(Renderer& renderer, vk::Image image, vk::ImageViewCreateInfo image_view_info) {
  return Image::borrow(renderer.gpu(), image, image_view_info);
}

Texture::Texture(Renderer& renderer) :
  Texture(renderer.gpu(), renderer.transfer(), renderer.descriptors()) {}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::load(Renderer& renderer, const std::filesystem::path& path) {
  return Texture::load(renderer.gpu(), renderer.transfer(), renderer.descriptors(), path);
}

hierro::StatusOr<std::unique_ptr<Texture>>
Texture::create(Renderer& renderer, const TextureDesc& desc) {
  return Texture::create(renderer.gpu(), renderer.transfer(), renderer.descriptors(), desc);
}

hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
AccelerationStructure::build_bottom_level(Renderer& renderer, const Geometry& geometry) {
  return AccelerationStructure::build_bottom_level(renderer.gpu(), geometry);
}

hierro::StatusOr<std::unique_ptr<AccelerationStructure>> AccelerationStructure::build_top_level(
  Renderer& renderer,
  std::span<const RayTracingInstance> instances
) {
  return AccelerationStructure::build_top_level(renderer.gpu(), instances);
}

std::unique_ptr<ResourceManager> ResourceManager::init(Renderer& renderer) {
  return ResourceManager::init(renderer.gpu(), renderer.transfer(), renderer.descriptors());
}

} // namespace hierro
