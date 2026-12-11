#include "hierro/render/vulkan/frame_scheduler.hpp"
#include "hierro/render/vulkan/render_graph_internal.hpp"
#include "hierro/render/vulkan/swapchain.hpp"
#include "hierro/render/vulkan/vk_result.hpp"
#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/renderer.hpp"
#include <format>
#include <limits>
#include <algorithm>
#include <cstring>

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
    HIERRO_ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_));
  }
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    HIERRO_ASSIGN_OR_RETURN(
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
  HIERRO_RETURN_IF_ERROR(this->create_command_pool());
  HIERRO_RETURN_IF_ERROR(this->create_command_buffers());
  HIERRO_RETURN_IF_ERROR(this->create_sync_objects());
  if (this->gpu_->gpu_timings_supported()) {
    for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
      VK_ASSIGN_OR_RETURN(
        auto pool,
        this->gpu_->device->device.createQueryPool(
          vk::QueryPoolCreateInfo()
            .setQueryType(vk::QueryType::eTimestamp)
            .setQueryCount(kTimestampCapacity)
        )
      );
      this->timestamp_pools_.emplace_back(std::move(pool));
    }
  }
  return hierro::Ok();
}

void FrameScheduler::mark_unusable(std::string_view reason) {
  this->unusable_ = true;
  this->unusable_reason_ = std::string(reason);
}

hierro::Status FrameScheduler::enable_occlusion_queries(uint32_t capacity) {
  if (capacity == 0) {
    return hierro::InvalidArgument("enable_occlusion_queries: capacity must be non-zero");
  }
  if (this->occlusion_capacity_ == capacity && !this->occlusion_pools_.empty()) {
    return hierro::Ok();
  }
  if (this->recording_) {
    return hierro::FailedPrecondition(
      "enable_occlusion_queries cannot run while a frame is recording"
    );
  }
  if (this->occlusion_capacity_ != 0) {
    this->wait_idle();
  }
  this->occlusion_pools_.clear();
  this->occlusion_capacity_ = 0;
  this->submitted_count_.fill(0);
  this->submitted_generation_.fill(0);
  this->query_active_.assign(capacity, 0);
  this->current_generation_ = 0;
  this->occlusion_results_ = {};
  for (int i = 0; i < MAX_FRAMES_IN_FLIGHT; ++i) {
    VK_ASSIGN_OR_RETURN(
      auto pool,
      this->gpu_->device->device.createQueryPool(
        vk::QueryPoolCreateInfo().setQueryType(vk::QueryType::eOcclusion).setQueryCount(capacity)
      )
    );
    this->occlusion_pools_.emplace_back(std::move(pool));
  }
  this->occlusion_capacity_ = capacity;
  return hierro::Ok();
}

uint32_t FrameScheduler::occlusion_query_capacity() const {
  return this->occlusion_capacity_;
}

const OcclusionQuerySnapshot& FrameScheduler::occlusion_results() const {
  return this->occlusion_results_;
}

uint64_t FrameScheduler::current_occlusion_generation() const {
  return this->occlusion_capacity_ == 0 ? 0 : this->current_generation_;
}

void FrameScheduler::reset_occlusion_queries(vk::raii::CommandBuffer& cb) {
  if (this->occlusion_capacity_ == 0 || this->occlusion_pools_.empty()) {
    return;
  }
  cb.resetQueryPool(*this->occlusion_pools_[this->frame_index_], 0, this->occlusion_capacity_);
}

hierro::Status FrameScheduler::begin_occlusion_query(uint32_t query_index) {
  if (this->occlusion_capacity_ == 0 || this->occlusion_pools_.empty()) {
    return hierro::NotInitialized("begin_occlusion_query: occlusion queries are disabled");
  }
  if (!this->recording_) {
    return hierro::FailedPrecondition("begin_occlusion_query: no frame is recording");
  }
  if (query_index >= this->occlusion_capacity_) {
    return hierro::InvalidArgument("begin_occlusion_query: query index out of range");
  }
  if (this->query_active_[query_index] != 0) {
    return hierro::FailedPrecondition("begin_occlusion_query: query already active");
  }
  auto& cb = this->command_buffers_[this->frame_index_];
  cb.beginQuery(*this->occlusion_pools_[this->frame_index_], query_index, {});
  this->query_active_[query_index] = 1;
  auto& count = this->submitted_count_[this->frame_index_];
  if (count == 0) {
    this->submitted_generation_[this->frame_index_] = this->current_generation_;
  }
  count = std::max(count, query_index + 1);
  return hierro::Ok();
}

hierro::Status FrameScheduler::end_occlusion_query(uint32_t query_index) {
  if (this->occlusion_capacity_ == 0 || this->occlusion_pools_.empty()) {
    return hierro::NotInitialized("end_occlusion_query: occlusion queries are disabled");
  }
  if (!this->recording_) {
    return hierro::FailedPrecondition("end_occlusion_query: no frame is recording");
  }
  if (query_index >= this->occlusion_capacity_) {
    return hierro::InvalidArgument("end_occlusion_query: query index out of range");
  }
  if (this->query_active_[query_index] == 0) {
    return hierro::FailedPrecondition("end_occlusion_query: query was not begun");
  }
  auto& cb = this->command_buffers_[this->frame_index_];
  cb.endQuery(*this->occlusion_pools_[this->frame_index_], query_index);
  this->query_active_[query_index] = 0;
  return hierro::Ok();
}

void FrameScheduler::collect_occlusion_results(uint32_t slot) {
  const uint32_t count = this->submitted_count_[slot];
  if (count == 0 || slot >= this->occlusion_pools_.size()) {
    return;
  }
  // Slots complete in a ring; never let an older slot overwrite a newer
  // published snapshot when the headless path collects twice.
  if (this->occlusion_results_.generation > this->submitted_generation_[slot]) {
    return;
  }
  constexpr size_t kEntryValues = 2; // 64-bit result followed by VkBool32 availability.
  constexpr size_t kStride = kEntryValues * sizeof(uint64_t);
  std::vector<uint64_t> values(static_cast<size_t>(count) * kEntryValues, 0);
  const vk::Device device = *this->gpu_->device->device;
  const auto result = device.getQueryPoolResults(
    *this->occlusion_pools_[slot],
    0,
    count,
    values.size() * sizeof(uint64_t),
    values.data(),
    kStride,
    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability
  );
  if (result != vk::Result::eSuccess && result != vk::Result::eNotReady) {
    this->occlusion_results_ = {};
    return;
  }
  OcclusionQuerySnapshot snapshot;
  snapshot.generation = this->submitted_generation_[slot];
  snapshot.samples.resize(count);
  snapshot.available.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    snapshot.samples[i] = values[static_cast<size_t>(i) * kEntryValues];
    snapshot.available[i] =
      (values[static_cast<size_t>(i) * kEntryValues + 1] & 0xFFFFFFFFu) != 0 ? 1 : 0;
  }
  this->occlusion_results_ = std::move(snapshot);
}

bool FrameScheduler::gpu_timings_supported() const {
  return this->gpu_ != nullptr && this->gpu_->gpu_timings_supported()
    && this->timestamp_pools_.size() == MAX_FRAMES_IN_FLIGHT;
}

const std::vector<PassTiming>& FrameScheduler::pass_timings() const {
  return this->pass_timings_;
}

float FrameScheduler::total_gpu_ms() const {
  return this->total_gpu_ms_;
}

void FrameScheduler::reset_gpu_timings(vk::raii::CommandBuffer& cb) {
  if (!this->gpu_timings_supported()) {
    return;
  }
  cb.resetQueryPool(*this->timestamp_pools_[this->frame_index_], 0, kTimestampCapacity);
  this->current_pass_names_.clear();
  this->current_pass_count_ = 0;
}

uint32_t FrameScheduler::begin_gpu_pass(
  vk::raii::CommandBuffer& cb,
  std::string_view name,
  bool compute,
  bool transfer
) {
  if (!this->gpu_timings_supported() || this->current_pass_count_ * 2u + 1u >= kTimestampCapacity) {
    return UINT32_MAX;
  }
  const uint32_t index = this->current_pass_count_++;
  cb.writeTimestamp(
    transfer    ? vk::PipelineStageFlagBits::eTransfer
      : compute ? vk::PipelineStageFlagBits::eComputeShader
                : vk::PipelineStageFlagBits::eTopOfPipe,
    *this->timestamp_pools_[this->frame_index_],
    2u * index
  );
  this->current_pass_names_.emplace_back(name);
  return index;
}

void FrameScheduler::end_gpu_pass(
  vk::raii::CommandBuffer& cb,
  uint32_t index,
  bool compute,
  bool transfer
) {
  if (!this->gpu_timings_supported() || index == UINT32_MAX) {
    return;
  }
  cb.writeTimestamp(
    transfer    ? vk::PipelineStageFlagBits::eTransfer
      : compute ? vk::PipelineStageFlagBits::eComputeShader
                : vk::PipelineStageFlagBits::eBottomOfPipe,
    *this->timestamp_pools_[this->frame_index_],
    2u * index + 1u
  );
}

void FrameScheduler::finish_gpu_timings() {
  if (!this->gpu_timings_supported()) {
    return;
  }
  this->submitted_pass_names_[this->frame_index_] = this->current_pass_names_;
  this->submitted_timestamp_count_[this->frame_index_] = this->current_pass_count_;
}

void FrameScheduler::collect_gpu_timings(uint32_t slot) {
  if (!this->gpu_timings_supported() || slot >= this->submitted_timestamp_count_.size()) {
    return;
  }
  const uint32_t pass_count = this->submitted_timestamp_count_[slot];
  if (pass_count == 0) {
    return;
  }
  const uint32_t query_count = pass_count * 2u;
  constexpr size_t kEntryValues = 2;
  constexpr size_t kStride = kEntryValues * sizeof(uint64_t);
  std::vector<uint64_t> values(static_cast<size_t>(query_count) * kEntryValues, 0);
  const vk::Device device = *this->gpu_->device->device;
  const auto result = device.getQueryPoolResults(
    *this->timestamp_pools_[slot],
    0,
    query_count,
    values.size() * sizeof(uint64_t),
    values.data(),
    kStride,
    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability
  );
  if (result != vk::Result::eSuccess && result != vk::Result::eNotReady) {
    return;
  }
  const auto& names = this->submitted_pass_names_[slot];
  std::vector<PassTiming> timings(names.size());
  float total = 0.f;
  for (size_t i = 0; i < names.size(); ++i) {
    timings[i].name = names[i];
    const size_t start_entry = i * 2u * kEntryValues;
    const size_t end_entry = start_entry + kEntryValues;
    const bool available =
      (values[start_entry + 1] & 0xffffffffu) != 0 && (values[end_entry + 1] & 0xffffffffu) != 0;
    if (!available) {
      continue;
    }
    const uint64_t start = values[start_entry];
    const uint64_t end = values[end_entry];
    // Some drivers return a null start timestamp for the first graphics pass
    // after a compute dispatch. Do not interpret that absolute end value as a
    // multi-second pass duration.
    if (start != 0 && end >= start) {
      timings[i].gpu_ms = float(end - start) * this->gpu_->timestamp_period_ns() * 1e-6f;
      total += timings[i].gpu_ms;
    }
  }
  this->pass_timings_ = std::move(timings);
  this->total_gpu_ms_ = total;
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
  if (this->gpu_timings_supported()) {
    this->collect_gpu_timings(this->frame_index_);
    this->current_pass_names_.clear();
    this->current_pass_count_ = 0;
  }
  if (this->occlusion_capacity_ != 0) {
    this->collect_occlusion_results(this->frame_index_);
    this->submitted_count_[this->frame_index_] = 0;
    this->submitted_generation_[this->frame_index_] = 0;
    std::fill(this->query_active_.begin(), this->query_active_.end(), 0);
    ++this->current_generation_;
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
  HIERRO_ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_));
  HIERRO_RETURN_IF_ERROR(this->create_sync_objects());
  HIERRO_RETURN_IF_ERROR(this->create_command_buffers());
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
  HIERRO_RETURN_IF_ERROR(this->begin_frame("present_frame"));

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
  HIERRO_RETURN_IF_ERROR(this->begin_frame("render_once"));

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
  // Headless rendering waits on the submission fence immediately; publish
  // query availability one frame earlier so RenderExtract can consume it.
  if (this->occlusion_capacity_ != 0) {
    this->collect_occlusion_results(this->frame_index_);
  }
  if (this->gpu_timings_supported()) {
    this->collect_gpu_timings(this->frame_index_);
  }
  this->frame_index_ = (this->frame_index_ + 1) % MAX_FRAMES_IN_FLIGHT;
  return hierro::Ok();
}

hierro::Status FrameScheduler::render_frame_to_external(
  RenderGraph& graph,
  const ExternalRenderTarget& target,
  const ExternalRenderSync& sync
) {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  if (
    !target.image || !target.image_view || target.format == vk::Format::eUndefined
    || target.extent.width == 0 || target.extent.height == 0
  ) {
    return hierro::InvalidArgument(
      "render_frame_to_external: image, view, format and non-zero extent are required"
    );
  }
  if (this->command_buffers_.empty() || this->in_flight_fences_.empty()) {
    return hierro::NotInitialized("render_frame_to_external: renderer not initialized");
  }
  HIERRO_RETURN_IF_ERROR(this->begin_frame("render_frame_to_external"));

  auto view_info = vk::ImageViewCreateInfo()
                     .setImage(target.image)
                     .setViewType(vk::ImageViewType::e2D)
                     .setFormat(target.format)
                     .setSubresourceRange(
                       { vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1 }
                     );
  HIERRO_ASSIGN_OR_RETURN(
    auto external_image,
    Image::borrow_external(*this->gpu_, target.image, target.image_view, view_info)
  );
  const RenderGraphExternalTarget graph_target {
    target.extent,
    target.render_area,
    target.initial_layout,
    target.final_layout,
    target.foreign_queue_family,
  };
  auto& command_buffer = this->command_buffers_[this->frame_index_];
  const auto& pre_render = sync.pre_render ? sync.pre_render : target.pre_render;
  auto execute_status = RenderGraphInternal::get(graph).execute(
    command_buffer,
    external_image.get(),
    &graph_target,
    pre_render
  );
  if (!execute_status) {
    // A pre-render error aborts before submission; keep the slot reusable.
    this->recording_ = false;
    return std::unexpected(execute_status.error());
  }

  auto reset_result =
    this->gpu_->device->device.resetFences(*this->in_flight_fences_[this->frame_index_]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  const auto command_info =
    vk::CommandBufferSubmitInfo().setCommandBuffer(*command_buffer);
  auto submit_info =
    vk::SubmitInfo2()
      .setCommandBufferInfoCount(1)
      .setPCommandBufferInfos(&command_info)
      .setWaitSemaphoreInfoCount(static_cast<uint32_t>(sync.wait_semaphores.size()))
      .setPWaitSemaphoreInfos(sync.wait_semaphores.data())
      .setSignalSemaphoreInfoCount(static_cast<uint32_t>(sync.signal_semaphores.size()))
      .setPSignalSemaphoreInfos(sync.signal_semaphores.data());
  const auto submit_result =
    this->gpu_->device->queue.submit2(submit_info, *this->in_flight_fences_[this->frame_index_]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to submit external frame: " + vk::to_string(submit_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  this->recording_ = false;
  this->last_submitted_frame_ = static_cast<int>(this->frame_index_);
  if (sync.wait_idle) {
    auto wait_status = this->gpu_->wait_for_fence(
      *this->in_flight_fences_[this->frame_index_],
      "render_frame_to_external: submit"
    );
    if (!wait_status) {
      this->mark_unusable(wait_status.error().message);
      return std::unexpected(wait_status.error());
    }
    if (this->occlusion_capacity_ != 0) {
      this->collect_occlusion_results(this->frame_index_);
    }
    if (this->gpu_timings_supported()) {
      this->collect_gpu_timings(this->frame_index_);
    }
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
  HIERRO_RETURN_IF_ERROR(buffer->flush(aligned, size));
  GpuAddress base = buffer->get_address();
  if (base > std::numeric_limits<GpuAddress>::max() - aligned) {
    return hierro::ResourceExhausted("alloc_transient: device address arithmetic overflow");
  }
  offset = aligned + size;
  return base + aligned;
}

} // namespace hierro
