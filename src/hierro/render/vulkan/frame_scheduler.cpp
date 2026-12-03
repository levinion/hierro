#include "hierro/render/vulkan/frame_scheduler.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vulkan/swapchain.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include "hierro/render/renderer.hpp"
#include <format>
#include <limits>
#include <cstring>
#include <spdlog/spdlog.h>

namespace hierro {

FrameScheduler::FrameScheduler(GpuContext& gpu) : gpu_(&gpu) {}

FrameScheduler::~FrameScheduler() = default;

bool FrameScheduler::has_surface() const {
  return this->gpu_->has_surface();
}

Swapchain* FrameScheduler::swapchain() const {
  return this->swapchain_.get();
}

void FrameScheduler::wait_idle() {
  if (this->gpu_->device && *this->gpu_->device->device) {
    this->gpu_->device->device.waitIdle();
  }
  this->flush_all_deletions();
}

void FrameScheduler::flush_frame_deletions(uint32_t slot) {
  if (slot >= this->deferred_deletions_.size()) {
    return;
  }
  std::vector<DeferredAction> pending;
  pending.swap(this->deferred_deletions_[slot]);
  for (auto& action : pending) {
    action.run();
  }
}

void FrameScheduler::flush_all_deletions() {
  for (uint32_t slot = 0; slot < this->deferred_deletions_.size(); ++slot) {
    this->flush_frame_deletions(slot);
  }
}

void FrameScheduler::reset_swapchain() {
  this->swapchain_.reset();
}

hierro::Status FrameScheduler::init() {
  auto* surface = this->gpu_->surface_provider.get();
  if (this->gpu_->has_surface() && surface && !surface->is_minimized()) {
    ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_));
  }
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    ASSIGN_OR_RETURN(
      auto buffer,
      BufferInternal::init(
        *this->gpu_,
        vk::BufferCreateInfo()
          .setSize(4 * 1024 * 1024)
          .setUsage(
            vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress
            | vk::BufferUsageFlagBits::eTransferSrc
          )
      )
    );
    this->transient_buffers_.emplace_back(std::move(buffer));
    this->transient_offsets_.push_back(0);
    this->gpu_->device->set_name(
      this->transient_buffers_.back()->buffer,
      "xfer:frame" + std::to_string(this->transient_buffers_.size() - 1)
    );
  }
  RETURN_IF_ERROR(this->create_command_pool());
  RETURN_IF_ERROR(this->create_command_buffers());
  RETURN_IF_ERROR(this->create_sync_objects());
  return hierro::Ok();
}

void FrameScheduler::mark_unusable(std::string_view reason) {
  this->unusable_ = true;
  this->unusable_reason_ = std::string(reason);
}

hierro::Status FrameScheduler::begin_frame(std::string_view what) {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  auto status = this->gpu_->wait_for_fence(*this->in_flight_fences_[this->frame_index_], what);
  if (!status) {
    this->mark_unusable(status.error().message);
    return std::unexpected(status.error());
  }
  this->flush_frame_deletions(this->frame_index_);
  this->transient_offsets_[this->frame_index_] = 0;
  this->recording_ = true;
  return hierro::Ok();
}

hierro::Status FrameScheduler::create_command_pool() {
  auto pool_info = vk::CommandPoolCreateInfo()
                     .setFlags(vk::CommandPoolCreateFlagBits::eResetCommandBuffer)
                     .setQueueFamilyIndex(this->gpu_->device->queue_index);
  VK_ASSIGN_OR_RETURN(this->command_pool_, this->gpu_->device->device.createCommandPool(pool_info));
  return hierro::Ok();
}

hierro::Status FrameScheduler::create_command_buffers() {
  auto alloc_info = vk::CommandBufferAllocateInfo()
                      .setCommandPool(this->command_pool_)
                      .setLevel(vk::CommandBufferLevel::ePrimary)
                      .setCommandBufferCount(MAX_FRAMES_IN_FLIGHT);
  VK_ASSIGN_OR_RETURN(auto commands, this->gpu_->device->device.allocateCommandBuffers(alloc_info));
  this->command_buffers_ = std::move(commands);
  for (size_t i = 0; i < this->command_buffers_.size(); i++) {
    this->gpu_->device->set_name(*this->command_buffers_[i], "cmd:frame" + std::to_string(i));
  }
  return hierro::Ok();
}

hierro::Status FrameScheduler::create_sync_objects() {
  this->present_complete_semaphores_.clear();
  this->render_finished_semaphores_.clear();
  this->in_flight_fences_.clear();
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    if (this->swapchain_) {
      VK_ASSIGN_OR_RETURN(auto acquired, this->gpu_->device->device.createSemaphore({}));
      this->present_complete_semaphores_.emplace_back(std::move(acquired));
    }
    VK_ASSIGN_OR_RETURN(
      auto in_flight_fence,
      this->gpu_->device->device.createFence(
        vk::FenceCreateInfo().setFlags(vk::FenceCreateFlagBits::eSignaled)
      )
    );
    this->in_flight_fences_.emplace_back(std::move(in_flight_fence));
  }
  this->images_in_flight_.clear();
  if (this->swapchain_) {
    this->images_in_flight_.assign(this->swapchain_->images.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < this->swapchain_->images.size(); ++i) {
      VK_ASSIGN_OR_RETURN(auto rendered, this->gpu_->device->device.createSemaphore({}));
      this->render_finished_semaphores_.emplace_back(std::move(rendered));
    }
  }
  return hierro::Ok();
}

hierro::Status FrameScheduler::recreate_swapchain(RenderGraph& graph) {
  if (this->gpu_->is_headless()) {
    return hierro::Ok();
  }
  auto* surface = this->gpu_->surface_provider.get();
  if (surface && surface->is_minimized()) {
    return hierro::Ok();
  }
  this->wait_idle();
  this->flush_all_deletions();
  this->recording_ = false;
  this->last_submitted_frame_ = -1;
  this->swapchain_ = nullptr;
  RenderGraphInternal::get(graph).reset_swapchain_states();
  this->render_finished_semaphores_.clear();
  this->present_complete_semaphores_.clear();
  this->in_flight_fences_.clear();
  this->images_in_flight_.clear();
  this->command_buffers_.clear();
  ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_));
  RETURN_IF_ERROR(this->create_sync_objects());
  RETURN_IF_ERROR(this->create_command_buffers());
  return hierro::Ok();
}

hierro::Status FrameScheduler::present_frame(RenderGraph& graph) {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  if (this->gpu_->is_headless()) {
    return hierro::FailedPrecondition(
      "present_frame() requires a windowed renderer; "
      "use render_once() + readback() for headless/offscreen"
    );
  }
  auto* surface = this->gpu_->surface_provider.get();
  if (surface && surface->is_minimized()) {
    return hierro::Ok();
  }
  const bool resized = surface && surface->consume_resized();
  if (!this->swapchain_ || resized) {
    auto status = this->recreate_swapchain(graph);
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  }
  if (!this->swapchain_) {
    return hierro::FailedPrecondition("present_frame: swapchain is unavailable");
  }
  RETURN_IF_ERROR(this->begin_frame("present_frame"));

  auto [result, image_index] = this->swapchain_->swapchain.acquireNextImage(
    UINT64_MAX,
    *this->present_complete_semaphores_[this->frame_index_],
    nullptr
  );
  if (result == vk::Result::eErrorOutOfDateKHR) {
    auto status = this->recreate_swapchain(graph);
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
  if (image_index >= this->images_in_flight_.size()) {
    this->mark_unusable("acquired swapchain image index is out of range");
    return hierro::Internal(this->unusable_reason_);
  }
  if (this->images_in_flight_[image_index] != VK_NULL_HANDLE) {
    auto status = this->gpu_->wait_for_fence(
      this->images_in_flight_[image_index],
      "present_frame: image fence"
    );
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  }

  auto& command_buffer = this->command_buffers_[this->frame_index_];
  auto execute_status = RenderGraphInternal::get(graph).execute(
    command_buffer,
    this->swapchain_->images[image_index].get()
  );
  if (!execute_status) {
    this->mark_unusable(execute_status.error().message);
    return std::unexpected(execute_status.error());
  }

  auto reset_result =
    this->gpu_->device->device.resetFences(*this->in_flight_fences_[this->frame_index_]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }

  vk::PipelineStageFlags wait_dst_stage_mask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
  auto submit_info = vk::SubmitInfo()
                       .setWaitSemaphoreCount(1)
                       .setWaitSemaphores(*this->present_complete_semaphores_[this->frame_index_])
                       .setWaitDstStageMask(wait_dst_stage_mask)
                       .setCommandBuffers(*this->command_buffers_[this->frame_index_])
                       .setSignalSemaphoreCount(1)
                       .setSignalSemaphores(*this->render_finished_semaphores_[image_index]);
  auto submit_result =
    this->gpu_->device->queue.submit(submit_info, *this->in_flight_fences_[this->frame_index_]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to submit frame: " + vk::to_string(submit_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  this->recording_ = false;
  this->last_submitted_frame_ = static_cast<int>(this->frame_index_);
  this->images_in_flight_[image_index] = *this->in_flight_fences_[this->frame_index_];

  auto present_info = vk::PresentInfoKHR()
                        .setWaitSemaphoreCount(1)
                        .setWaitSemaphores(*this->render_finished_semaphores_[image_index])
                        .setSwapchainCount(1)
                        .setSwapchains(*this->swapchain_->swapchain)
                        .setPImageIndices(&image_index);
  result = this->gpu_->device->queue.presentKHR(present_info);

  const bool resized_after_present = surface && surface->consume_resized();
  if (
    result == vk::Result::eSuboptimalKHR || result == vk::Result::eErrorOutOfDateKHR
    || resized_after_present
  ) {
    auto status = this->recreate_swapchain(graph);
    if (!status) {
      this->mark_unusable(status.error().message);
      return std::unexpected(status.error());
    }
  } else if (result != vk::Result::eSuccess) {
    this->mark_unusable("failed to present: " + vk::to_string(result));
    return hierro::DeviceError(this->unusable_reason_);
  }

  this->frame_index_ = (this->frame_index_ + 1) % MAX_FRAMES_IN_FLIGHT;
  return hierro::Ok();
}

hierro::Status FrameScheduler::render_once(RenderGraph& graph) {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  if (this->command_buffers_.empty() || this->in_flight_fences_.empty()) {
    return hierro::NotInitialized("render_once: renderer not initialized");
  }
  RETURN_IF_ERROR(this->begin_frame("render_once"));

  auto& command_buffer = this->command_buffers_[this->frame_index_];
  auto execute_status = RenderGraphInternal::get(graph).execute(command_buffer, nullptr);
  if (!execute_status) {
    return std::unexpected(execute_status.error());
  }
  auto reset_result =
    this->gpu_->device->device.resetFences(*this->in_flight_fences_[this->frame_index_]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  auto submit_info =
    vk::SubmitInfo().setCommandBuffers(*this->command_buffers_[this->frame_index_]);
  auto submit_result =
    this->gpu_->device->queue.submit(submit_info, *this->in_flight_fences_[this->frame_index_]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to submit frame: " + vk::to_string(submit_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  this->recording_ = false;
  this->last_submitted_frame_ = static_cast<int>(this->frame_index_);
  auto wait_status =
    this->gpu_->wait_for_fence(*this->in_flight_fences_[this->frame_index_], "render_once: submit");
  if (!wait_status) {
    this->mark_unusable(wait_status.error().message);
    return std::unexpected(wait_status.error());
  }
  this->frame_index_ = (this->frame_index_ + 1) % MAX_FRAMES_IN_FLIGHT;
  return hierro::Ok();
}

hierro::Status FrameScheduler::render_frame(RenderGraph& graph) {
  if (this->gpu_->is_headless()) {
    return this->render_once(graph);
  }
  return this->present_frame(graph);
}

hierro::StatusOr<GpuAddress>
FrameScheduler::alloc_transient(const void* data, size_t size, size_t align) {
  if (this->transient_buffers_.empty()) {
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
  auto& buffer = this->transient_buffers_[this->frame_index_];
  size_t& offset = this->transient_offsets_[this->frame_index_];
  if (align - 1 > std::numeric_limits<size_t>::max() - offset) {
    return hierro::ResourceExhausted("alloc_transient: alignment arithmetic overflow");
  }
  size_t aligned = (offset + align - 1) & ~(align - 1);
  auto mapped = buffer->mapped();
  if (mapped.empty()) {
    return hierro::FailedPrecondition("alloc_transient: transient buffer is not host-visible");
  }
  if (aligned > mapped.size() || size > mapped.size() - aligned) {
    return hierro::ResourceExhausted(
      std::format(
        "alloc_transient: frame {} overflow (need {} + {}, limit {})",
        this->frame_index_,
        aligned,
        size,
        mapped.size()
      )
    );
  }
  auto destination = mapped.subspan(aligned, size);
  memcpy(destination.data(), data, size);
  RETURN_IF_ERROR(buffer->flush(aligned, size));
  GpuAddress base = buffer->get_address();
  if (base > std::numeric_limits<GpuAddress>::max() - aligned) {
    return hierro::ResourceExhausted("alloc_transient: device address arithmetic overflow");
  }
  offset = aligned + size;
  return base + aligned;
}

} // namespace hierro
