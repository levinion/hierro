#include "hierro/render/vulkan/graph/frame_scheduler.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/vulkan/resource/transfer_manager.hpp"
#include "hierro/render/vulkan/device/swapchain.hpp"
#include "hierro/render/vulkan/device/vk_result.hpp"
#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/format.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include <array>
#include <chrono>
#include <format>
#include <limits>
#include <algorithm>
#include <cstring>

namespace hierro {
namespace {
  float elapsed_ms(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<float, std::milli>(
      std::chrono::steady_clock::now() - start
    ).count();
  }
} // namespace

FrameScheduler::FrameScheduler(GpuContext& gpu) : gpu_(&gpu) {}

FrameScheduler::~FrameScheduler() {
  if (this->gpu_ && this->gpu_->device && *this->gpu_->device->device) {
    this->gpu_->device->device.waitIdle();
  }
  this->fallback_completed_serial_ =
    std::max(this->fallback_completed_serial_, this->last_submitted_serial_);
  // The device is idle, so every queued action is safe to run now, including
  // entries keyed to serials that were never submitted. Loop so actions that
  // defer further releases from their callbacks are drained too.
  bool has_slot_actions = true;
  while (!this->timeline_releases_.empty() || has_slot_actions) {
    this->flush_all_deletions();
    this->drain_timeline_releases();
    has_slot_actions = false;
    for (const auto& slot_actions : this->deferred_deletions_) {
      has_slot_actions = has_slot_actions || !slot_actions.empty();
    }
  }
}

bool FrameScheduler::has_surface() const {
  return this->gpu_->has_surface();
}

Swapchain* FrameScheduler::swapchain() const {
  return this->swapchain_.get();
}

Image* FrameScheduler::headless_output() const {
  return this->headless_output_.get();
}

void FrameScheduler::wait_idle() {
  if (this->gpu_->device && *this->gpu_->device->device) {
    this->gpu_->device->device.waitIdle();
  }
  this->fallback_completed_serial_ =
    std::max(this->fallback_completed_serial_, this->last_submitted_serial_);
  (void)this->collect_released();
  this->flush_all_deletions();
  (void)this->collect_released();
}

void FrameScheduler::flush_frame_deletions(uint32_t slot) {
  if (slot >= this->deferred_deletions_.size()) {
    return;
  }
  std::vector<MoveOnlyFunction<void()>> pending;
  pending.swap(this->deferred_deletions_[slot]);
  for (auto& action : pending) {
    if (action) {
      action();
    }
  }
}

void FrameScheduler::flush_all_deletions() {
  for (uint32_t slot = 0; slot < this->deferred_deletions_.size(); ++slot) {
    this->flush_frame_deletions(slot);
  }
}

bool FrameScheduler::has_timeline_semaphore() const {
  return static_cast<bool>(*this->timeline_semaphore_);
}

uint64_t FrameScheduler::last_submitted_serial() const {
  return this->last_submitted_serial_;
}

uint64_t FrameScheduler::next_submit_serial() const {
  return this->next_submit_serial_;
}

uint64_t FrameScheduler::completed_serial() const {
  if (
    !this->has_timeline_semaphore() || !this->gpu_->device
    || !*this->gpu_->device->device
  ) {
    return this->fallback_completed_serial_;
  }
  uint64_t value = 0;
  const vk::Device device = *this->gpu_->device->device;
  const auto result = device.getSemaphoreCounterValue(*this->timeline_semaphore_, &value);
  if (result != vk::Result::eSuccess) {
    return this->fallback_completed_serial_;
  }
  this->fallback_completed_serial_ = std::max(this->fallback_completed_serial_, value);
  return this->fallback_completed_serial_;
}

void FrameScheduler::note_submitted_serial(uint64_t serial, uint32_t slot) {
  this->last_submitted_serial_ = serial;
  this->next_submit_serial_ = serial + 1;
  if (slot < this->submitted_serials_.size()) {
    this->submitted_serials_[slot] = serial;
  }
}

std::optional<vk::SemaphoreSubmitInfo>
FrameScheduler::timeline_signal_info(uint64_t serial) const {
  if (!this->has_timeline_semaphore()) {
    return std::nullopt;
  }
  return vk::SemaphoreSubmitInfo()
    .setSemaphore(*this->timeline_semaphore_)
    .setValue(serial)
    .setStageMask(vk::PipelineStageFlagBits2::eBottomOfPipe);
}

hierro::StatusOr<uint64_t> FrameScheduler::submit_frame_commands(
  std::string_view failure_message,
  std::span<const vk::SemaphoreSubmitInfo> wait_semaphores,
  std::span<const vk::SemaphoreSubmitInfo> signal_semaphores
) {
  const uint32_t slot = this->frame_index_;
  const uint64_t serial = this->next_submit_serial_;
  const auto command_info =
    vk::CommandBufferSubmitInfo().setCommandBuffer(*this->command_buffers_[slot]);
  std::vector<vk::SemaphoreSubmitInfo> signal_infos(
    signal_semaphores.begin(),
    signal_semaphores.end()
  );
  if (auto timeline_signal = this->timeline_signal_info(serial)) {
    signal_infos.push_back(*timeline_signal);
  }
  auto submit_info =
    vk::SubmitInfo2()
      .setCommandBufferInfoCount(1)
      .setPCommandBufferInfos(&command_info)
      .setWaitSemaphoreInfoCount(static_cast<uint32_t>(wait_semaphores.size()))
      .setPWaitSemaphoreInfos(wait_semaphores.data())
      .setSignalSemaphoreInfoCount(static_cast<uint32_t>(signal_infos.size()))
      .setPSignalSemaphoreInfos(signal_infos.data());
  const auto submit_result =
    this->gpu_->device->queue.submit2(submit_info, *this->in_flight_fences_[slot]);
  if (submit_result != vk::Result::eSuccess) {
    this->mark_unusable(
      std::string(failure_message) + ": " + vk::to_string(submit_result)
    );
    return hierro::DeviceError(this->unusable_reason_);
  }
  if (!this->has_timeline_semaphore()) {
    // begin_frame() already waited this slot's fence, so its previous serial
    // is complete; advance the fence-based fallback before recording the new
    // serial in submitted_serials_[slot].
    this->fallback_completed_serial_ = std::max(
      this->fallback_completed_serial_,
      this->submitted_serials_[slot]
    );
  }
  this->note_submitted_serial(serial, slot);
  return serial;
}

hierro::StatusOr<uint64_t> FrameScheduler::reset_fence_and_submit(
  std::string_view failure_message,
  std::span<const vk::SemaphoreSubmitInfo> wait_semaphores,
  std::span<const vk::SemaphoreSubmitInfo> signal_semaphores,
  std::vector<std::unique_ptr<BufferInternal>>& retired_stagings
) {
  const auto reset_result =
    this->gpu_->device->device.resetFences(*this->in_flight_fences_[this->frame_index_]);
  if (reset_result != vk::Result::eSuccess) {
    this->mark_unusable("failed to reset frame fence: " + vk::to_string(reset_result));
    return hierro::DeviceError(this->unusable_reason_);
  }
  HIERRO_ASSIGN_OR_RETURN(
    auto serial,
    this->submit_frame_commands(
      failure_message,
      wait_semaphores,
      signal_semaphores
    )
  );
  if (!retired_stagings.empty()) {
    this->defer_release_at(
      serial,
      [stagings = std::move(retired_stagings)]() mutable { stagings.clear(); }
    );
  }
  this->recording_ = false;
  this->last_submitted_frame_ = static_cast<int>(this->frame_index_);
  return serial;
}

hierro::Status FrameScheduler::wait_submitted_frame(
  uint64_t serial,
  std::string_view what,
  bool collect_timeline_releases
) {
  auto wait_status =
    this->gpu_->wait_for_fence(*this->in_flight_fences_[this->frame_index_], what);
  if (!wait_status) {
    this->mark_unusable(wait_status.error().message);
    return std::unexpected(wait_status.error());
  }
  this->fallback_completed_serial_ = std::max(this->fallback_completed_serial_, serial);
  if (collect_timeline_releases) {
    (void)this->collect_released();
  }
  if (this->occlusion_capacity_ != 0) {
    this->collect_occlusion_results(this->frame_index_);
  }
  if (this->gpu_timings_supported()) {
    this->collect_gpu_timings(this->frame_index_);
  }
  return hierro::Ok();
}

void FrameScheduler::defer_release_at(uint64_t serial, MoveOnlyFunction<void()> action) {
  if (!action) {
    return;
  }
  // Always enqueue: collect_released() (called from begin_frame(),
  // wait_serial() and wait_idle()) runs entries whose serial has completed,
  // and the destructor drains whatever remains.
  this->timeline_releases_.push_back(TimelineRelease { serial, std::move(action) });
}

void FrameScheduler::drain_timeline_releases() {
  std::vector<TimelineRelease> pending;
  pending.swap(this->timeline_releases_);
  for (auto& entry : pending) {
    if (entry.action) {
      entry.action();
    }
  }
}

size_t FrameScheduler::pending_release_count() const {
  return this->timeline_releases_.size();
}

bool FrameScheduler::has_pending_releases() const {
  return !this->timeline_releases_.empty();
}

size_t FrameScheduler::collect_released() {
  size_t released = 0;
  while (!this->timeline_releases_.empty()) {
    const uint64_t completed = this->completed_serial();
    std::vector<TimelineRelease> ready;
    std::vector<TimelineRelease> pending;
    ready.reserve(this->timeline_releases_.size());
    pending.reserve(this->timeline_releases_.size());
    for (auto& entry : this->timeline_releases_) {
      if (entry.serial <= completed) {
        ready.push_back(std::move(entry));
      } else {
        pending.push_back(std::move(entry));
      }
    }
    this->timeline_releases_.swap(pending);
    if (ready.empty()) {
      break;
    }
    released += ready.size();
    for (auto& entry : ready) {
      if (entry.action) {
        entry.action();
      }
    }
    // Callbacks may have deferred further releases; loop to pick up any
    // that are already complete under a fresh counter read.
  }
  return released;
}

hierro::Status FrameScheduler::wait_serial(uint64_t serial, uint64_t timeout_ns) {
  if (serial == 0 || serial <= this->completed_serial()) {
    (void)this->collect_released();
    return hierro::Ok();
  }
  if (this->has_timeline_semaphore() && *this->gpu_->device->device) {
    // Named arrays: the wait-info struct only borrows these pointers.
    const std::array<vk::Semaphore, 1> semaphores { *this->timeline_semaphore_ };
    const std::array<uint64_t, 1> values { serial };
    const auto wait_info = vk::SemaphoreWaitInfo({}, 1, semaphores.data(), values.data());
    const vk::Device device = *this->gpu_->device->device;
    const auto result = device.waitSemaphores(wait_info, timeout_ns);
    if (result == vk::Result::eTimeout) {
      return hierro::DeadlineExceeded(
        std::format("wait_serial: timed out waiting for serial {}", serial)
      );
    }
    if (result != vk::Result::eSuccess) {
      return hierro::DeviceError(
        std::format("wait_serial: vkWaitSemaphores failed: {}", vk::to_string(result))
      );
    }
    (void)this->collect_released();
    return hierro::Ok();
  }
  // No timeline semaphore (device lacks the feature): the timeout cannot be
  // honoured precisely, so fall back to draining the device.
  this->wait_idle();
  return hierro::Ok();
}

hierro::Status FrameScheduler::create_timeline_semaphore() {
  if (!this->gpu_->device->timeline_semaphore_enabled) {
    // Serials still advance per submission; completion falls back to the
    // frame fences (see fallback_completed_serial_).
    return hierro::Ok();
  }
  const auto type_info = vk::SemaphoreTypeCreateInfo()
                           .setSemaphoreType(vk::SemaphoreType::eTimeline)
                           .setInitialValue(0);
  const auto create_info = vk::SemaphoreCreateInfo().setPNext(&type_info);
  VK_ASSIGN_OR_RETURN(
    this->timeline_semaphore_,
    this->gpu_->device->device.createSemaphore(create_info)
  );
  this->gpu_->device->set_name(
    vk::ObjectType::eSemaphore,
    reinterpret_cast<uint64_t>(static_cast<VkSemaphore>(*this->timeline_semaphore_)),
    "sync:timeline"
  );
  return hierro::Ok();
}

void FrameScheduler::reset_swapchain() {
  this->swapchain_.reset();
}

hierro::Status FrameScheduler::recreate_headless_output() {
  if (!this->gpu_->is_headless()) {
    return hierro::Ok();
  }
  const auto extent = this->gpu_->headless_extent;
  if (extent.width == 0 || extent.height == 0) {
    return hierro::InvalidArgument("recreate_headless_output: extent must be non-zero");
  }
  auto info = vk::ImageCreateInfo()
                .setImageType(vk::ImageType::e2D)
                .setExtent({ extent.width, extent.height, 1 })
                .setMipLevels(1)
                .setArrayLayers(1)
                .setFormat(to_vk(this->gpu_->headless_format))
                .setTiling(vk::ImageTiling::eOptimal)
                .setInitialLayout(vk::ImageLayout::eUndefined)
                .setUsage(
                  vk::ImageUsageFlagBits::eColorAttachment
                  | vk::ImageUsageFlagBits::eTransferSrc
                )
                .setSamples(vk::SampleCountFlagBits::e1)
                .setSharingMode(vk::SharingMode::eExclusive);
  HIERRO_ASSIGN_OR_RETURN(this->headless_output_, Image::init(*this->gpu_, info));
  this->gpu_->device->set_name(
    this->headless_output_->image,
    "rt:headless.swapchain"
  );
  this->gpu_->device->set_name(
    *this->headless_output_->image_view,
    "rt:headless.swapchain.view"
  );
  return hierro::Ok();
}

hierro::Status FrameScheduler::init() {
  auto* surface = this->gpu_->surface_provider.get();
  if (this->gpu_->has_surface() && surface && !surface->is_minimized()) {
    HIERRO_ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_, this->present_mode_));
  }
  if (this->gpu_->is_headless()) {
    HIERRO_RETURN_IF_ERROR(this->recreate_headless_output());
  }
  for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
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
  HIERRO_RETURN_IF_ERROR(this->create_timeline_semaphore());
  if (this->gpu_->gpu_timings_supported()) {
    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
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

hierro::Status FrameScheduler::ensure_usable() const {
  if (this->unusable_) {
    return hierro::FailedPrecondition(
      "renderer cannot continue after a failed frame: " + this->unusable_reason_
    );
  }
  return hierro::Ok();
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
  for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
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

const OcclusionQueryResults& FrameScheduler::occlusion_results() const {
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
  // published readback when the headless path collects twice.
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
  OcclusionQueryResults readback;
  readback.generation = this->submitted_generation_[slot];
  readback.samples.resize(count);
  readback.available.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    readback.samples[i] = values[static_cast<size_t>(i) * kEntryValues];
    readback.available[i] =
      (values[static_cast<size_t>(i) * kEntryValues + 1] & 0xFFFFFFFFu) != 0 ? 1 : 0;
  }
  this->occlusion_results_ = std::move(readback);
}

bool FrameScheduler::gpu_timings_supported() const {
  return this->gpu_ != nullptr && this->gpu_->gpu_timings_supported()
    && this->timestamp_pools_.size() == kMaxFramesInFlight;
}

const std::vector<PassTiming>& FrameScheduler::pass_timings() const {
  return this->pass_timings_;
}

float FrameScheduler::total_gpu_ms() const {
  return this->total_gpu_ms_;
}

RenderCpuTimings FrameScheduler::cpu_timings() const {
  return this->cpu_timings_;
}

float FrameScheduler::gpu_frame_ms() const {
  return this->gpu_frame_ms_;
}

void FrameScheduler::reset_gpu_timings(vk::raii::CommandBuffer& cb) {
  if (!this->gpu_timings_supported()) {
    return;
  }
  cb.resetQueryPool(*this->timestamp_pools_[this->frame_index_], 0, kTimestampCapacity);
  this->current_pass_names_.clear();
  this->current_pass_count_ = 0;
}

void FrameScheduler::write_gpu_frame_start(vk::raii::CommandBuffer& cb) {
  if (!this->gpu_timings_supported()) {
    return;
  }
  cb.writeTimestamp(
    vk::PipelineStageFlagBits::eTopOfPipe,
    *this->timestamp_pools_[this->frame_index_],
    kFrameStartQuery
  );
}

void FrameScheduler::write_gpu_frame_end(vk::raii::CommandBuffer& cb) {
  if (!this->gpu_timings_supported()) {
    return;
  }
  cb.writeTimestamp(
    vk::PipelineStageFlagBits::eBottomOfPipe,
    *this->timestamp_pools_[this->frame_index_],
    kFrameEndQuery
  );
}

uint32_t FrameScheduler::begin_gpu_pass(
  vk::raii::CommandBuffer& cb,
  std::string_view name,
  bool compute,
  bool transfer
) {
  if (
    !this->gpu_timings_supported()
    || !(this->current_pass_count_ * 2u + 2u < kFrameStartQuery)
  ) {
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
  this->submitted_frame_[this->frame_index_] = true;
}

void FrameScheduler::collect_gpu_timings(uint32_t slot) {
  if (
    !this->gpu_timings_supported() || slot >= this->submitted_timestamp_count_.size()
    || !this->submitted_frame_[slot]
  ) {
    return;
  }
  const vk::Device device = *this->gpu_->device->device;
  constexpr size_t kEntryValues = 2;
  constexpr size_t kStride = kEntryValues * sizeof(uint64_t);
  std::array<uint64_t, 4> frame_values {};
  const auto frame_result = device.getQueryPoolResults(
    *this->timestamp_pools_[slot],
    kFrameStartQuery,
    2,
    frame_values.size() * sizeof(uint64_t),
    frame_values.data(),
    kStride,
    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability
  );
  uint64_t frame_start = 0;
  uint64_t frame_end = 0;
  bool frame_span_valid = false;
  if (frame_result == vk::Result::eSuccess || frame_result == vk::Result::eNotReady) {
    const bool available =
      (frame_values[1] & 0xffffffffu) != 0 && (frame_values[3] & 0xffffffffu) != 0;
    frame_start = frame_values[0];
    frame_end = frame_values[2];
    frame_span_valid = available && frame_start != 0 && frame_end >= frame_start;
    this->gpu_frame_ms_ = frame_span_valid
      ? float(frame_end - frame_start) * this->gpu_->timestamp_period_ns() * 1e-6f
      : 0.f;
  } else {
    this->gpu_frame_ms_ = 0.f;
  }

  const uint32_t pass_count = this->submitted_timestamp_count_[slot];
  if (pass_count > 0) {
    const uint32_t query_count = pass_count * 2u;
    std::vector<uint64_t> values(static_cast<size_t>(query_count) * kEntryValues, 0);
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
        (values[start_entry + 1] & 0xffffffffu) != 0
        && (values[end_entry + 1] & 0xffffffffu) != 0;
      if (!available) {
        continue;
      }
      const uint64_t start = values[start_entry];
      const uint64_t end = values[end_entry];
      // Some drivers return a null or stale start timestamp for the first
      // graphics pass after a compute dispatch. Reject timestamps outside the
      // frame span so stale query-pool values never become multi-second pass
      // durations after the pass list is reordered.
      const bool within_frame =
        !frame_span_valid || (start >= frame_start && end <= frame_end);
      if (start != 0 && end >= start && within_frame) {
        timings[i].gpu_ms = float(end - start) * this->gpu_->timestamp_period_ns() * 1e-6f;
        total += timings[i].gpu_ms;
      }
    }
    this->pass_timings_ = std::move(timings);
    this->total_gpu_ms_ = total;
  } else {
    this->pass_timings_.clear();
    this->total_gpu_ms_ = 0.f;
  }
}

void FrameScheduler::update_cpu_timings(
  float wait_ms,
  float record_ms,
  float submit_ms,
  float present_ms
) {
  if (!this->cpu_timings_initialized_) {
    this->cpu_timings_ = RenderCpuTimings {
      .wait_ms = wait_ms,
      .record_ms = record_ms,
      .submit_ms = submit_ms,
      .present_ms = present_ms,
    };
    this->cpu_timings_initialized_ = true;
    return;
  }
  constexpr float kEmaAlpha = 0.1f;
  this->cpu_timings_.wait_ms += (wait_ms - this->cpu_timings_.wait_ms) * kEmaAlpha;
  this->cpu_timings_.record_ms += (record_ms - this->cpu_timings_.record_ms) * kEmaAlpha;
  this->cpu_timings_.submit_ms += (submit_ms - this->cpu_timings_.submit_ms) * kEmaAlpha;
  this->cpu_timings_.present_ms += (present_ms - this->cpu_timings_.present_ms) * kEmaAlpha;
}

hierro::Status FrameScheduler::begin_frame(std::string_view what) {
  HIERRO_RETURN_IF_ERROR(this->ensure_usable());
  auto status = this->gpu_->wait_for_fence(*this->in_flight_fences_[this->frame_index_], what);
  if (!status) {
    this->mark_unusable(status.error().message);
    return std::unexpected(status.error());
  }
  this->fallback_completed_serial_ = std::max(
    this->fallback_completed_serial_,
    this->submitted_serials_[this->frame_index_]
  );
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
  (void)this->collect_released();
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
                      .setCommandBufferCount(kMaxFramesInFlight);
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
  for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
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
  HIERRO_ASSIGN_OR_RETURN(this->swapchain_, Swapchain::init(*this->gpu_, this->present_mode_));
  HIERRO_RETURN_IF_ERROR(this->create_sync_objects());
  HIERRO_RETURN_IF_ERROR(this->create_command_buffers());
  return hierro::Ok();
}

void FrameScheduler::set_initial_present_mode(PresentMode mode) {
  this->present_mode_ = mode;
}

PresentMode FrameScheduler::present_mode() const {
  return this->present_mode_;
}

hierro::Status FrameScheduler::set_present_mode(PresentMode mode, RenderGraph& graph) {
  if (mode == this->present_mode_) {
    return hierro::Ok();
  }
  if (this->gpu_->has_surface() && this->recording_) {
    return hierro::FailedPrecondition(
      "set_present_mode cannot run while a frame is recording"
    );
  }
  const auto previous = this->present_mode_;
  this->present_mode_ = mode;
  if (!this->gpu_->has_surface()) {
    return hierro::Ok();
  }
  auto status = this->recreate_swapchain(graph);
  if (!status) {
    this->present_mode_ = previous;
    return status;
  }
  return hierro::Ok();
}

hierro::Status FrameScheduler::present_frame(RenderGraph& graph) {
  HIERRO_RETURN_IF_ERROR(this->ensure_usable());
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
  const auto wait_start = std::chrono::steady_clock::now();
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
  const float wait_ms = elapsed_ms(wait_start);

  auto& command_buffer = this->command_buffers_[this->frame_index_];
  std::vector<std::unique_ptr<BufferInternal>> retired_stagings;
  const std::function<hierro::Status(vk::CommandBuffer)> pre_record =
    [&](vk::CommandBuffer cb) -> hierro::Status {
    if (this->transfer_) {
      this->transfer_->record_pending_uploads(cb, retired_stagings);
    }
    return hierro::Ok();
  };
  const auto record_start = std::chrono::steady_clock::now();
  auto execute_status = RenderGraphInternal::get(graph).execute(
    command_buffer,
    this->swapchain_->images[image_index].get(),
    nullptr,
    pre_record
  );
  if (!execute_status) {
    this->mark_unusable(execute_status.error().message);
    return std::unexpected(execute_status.error());
  }
  const float record_ms = elapsed_ms(record_start);

  const auto wait_info = vk::SemaphoreSubmitInfo()
                           .setSemaphore(*this->present_complete_semaphores_[this->frame_index_])
                           .setStageMask(vk::PipelineStageFlagBits2::eColorAttachmentOutput);
  const auto render_finished_info =
    vk::SemaphoreSubmitInfo()
      .setSemaphore(*this->render_finished_semaphores_[image_index])
      .setStageMask(vk::PipelineStageFlagBits2::eBottomOfPipe);
  const auto submit_start = std::chrono::steady_clock::now();
  HIERRO_ASSIGN_OR_RETURN(
    auto serial,
    this->reset_fence_and_submit(
      "failed to submit frame",
      std::span<const vk::SemaphoreSubmitInfo>(&wait_info, 1),
      std::span<const vk::SemaphoreSubmitInfo>(&render_finished_info, 1),
      retired_stagings
    )
  );
  const float submit_ms = elapsed_ms(submit_start);
  (void)serial;
  this->images_in_flight_[image_index] = *this->in_flight_fences_[this->frame_index_];

  auto present_info = vk::PresentInfoKHR()
                        .setWaitSemaphoreCount(1)
                        .setWaitSemaphores(*this->render_finished_semaphores_[image_index])
                        .setSwapchainCount(1)
                        .setSwapchains(*this->swapchain_->swapchain)
                        .setPImageIndices(&image_index);
  const auto present_start = std::chrono::steady_clock::now();
  result = this->gpu_->device->queue.presentKHR(present_info);
  const float present_ms = elapsed_ms(present_start);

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

  this->update_cpu_timings(wait_ms, record_ms, submit_ms, present_ms);
  this->frame_index_ = (this->frame_index_ + 1) % kMaxFramesInFlight;
  return hierro::Ok();
}

hierro::Status FrameScheduler::render_once(RenderGraph& graph) {
  HIERRO_RETURN_IF_ERROR(this->ensure_usable());
  if (this->command_buffers_.empty() || this->in_flight_fences_.empty()) {
    return hierro::NotInitialized("render_once: renderer not initialized");
  }
  const auto wait_start = std::chrono::steady_clock::now();
  HIERRO_RETURN_IF_ERROR(this->begin_frame("render_once"));
  float wait_ms = elapsed_ms(wait_start);

  auto& command_buffer = this->command_buffers_[this->frame_index_];
  std::vector<std::unique_ptr<BufferInternal>> retired_stagings;
  const std::function<hierro::Status(vk::CommandBuffer)> pre_record =
    [&](vk::CommandBuffer cb) -> hierro::Status {
    if (this->transfer_) {
      this->transfer_->record_pending_uploads(cb, retired_stagings);
    }
    return hierro::Ok();
  };
  const auto record_start = std::chrono::steady_clock::now();
  auto execute_status = RenderGraphInternal::get(graph).execute(
    command_buffer,
    this->headless_output_.get(),
    nullptr,
    pre_record
  );
  if (!execute_status) {
    this->recording_ = false;
    return std::unexpected(execute_status.error());
  }
  const float record_ms = elapsed_ms(record_start);
  const auto submit_start = std::chrono::steady_clock::now();
  HIERRO_ASSIGN_OR_RETURN(
    auto serial,
    this->reset_fence_and_submit(
      "failed to submit frame",
      std::span<const vk::SemaphoreSubmitInfo> {},
      std::span<const vk::SemaphoreSubmitInfo> {},
      retired_stagings
    )
  );
  const float submit_ms = elapsed_ms(submit_start);
  // Headless rendering waits on the submission fence immediately; publish
  // query availability one frame earlier so RenderExtract can consume it.
  const auto fence_wait_start = std::chrono::steady_clock::now();
  HIERRO_RETURN_IF_ERROR(
    this->wait_submitted_frame(serial, "render_once: submit", false)
  );
  wait_ms += elapsed_ms(fence_wait_start);
  if (this->gpu_timings_supported()) {
    this->submitted_frame_[this->frame_index_] = false;
  }
  this->update_cpu_timings(wait_ms, record_ms, submit_ms, 0.f);
  this->frame_index_ = (this->frame_index_ + 1) % kMaxFramesInFlight;
  return hierro::Ok();
}

hierro::Status FrameScheduler::render_frame_to_external(
  RenderGraph& graph,
  const ExternalRenderTarget& target,
  const ExternalRenderSync& sync
) {
  HIERRO_RETURN_IF_ERROR(this->ensure_usable());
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
  const auto image_barriers = sync.image_barriers;
  std::vector<std::unique_ptr<BufferInternal>> retired_stagings;
  const std::function<hierro::Status(vk::CommandBuffer)> pre_record =
    [&](vk::CommandBuffer cb) -> hierro::Status {
    if (this->transfer_) {
      this->transfer_->record_pending_uploads(cb, retired_stagings);
    }
    if (!image_barriers.empty()) {
      cb.pipelineBarrier2(vk::DependencyInfo().setImageMemoryBarriers(image_barriers));
    }
    if (pre_render) {
      return pre_render(cb);
    }
    return hierro::Ok();
  };
  auto execute_status = RenderGraphInternal::get(graph).execute(
    command_buffer,
    external_image.get(),
    &graph_target,
    pre_record,
    sync.post_render
  );
  if (!execute_status) {
    // A pre-render or post-render error aborts before submission; keep the
    // slot reusable.
    this->recording_ = false;
    return std::unexpected(execute_status.error());
  }

  HIERRO_ASSIGN_OR_RETURN(
    auto serial,
    this->reset_fence_and_submit(
      "failed to submit external frame",
      sync.wait_semaphores,
      sync.signal_semaphores,
      retired_stagings
    )
  );
  if (sync.out_submit_serial != nullptr) {
    *sync.out_submit_serial = serial;
  }
  if (sync.wait_idle) {
    HIERRO_RETURN_IF_ERROR(
      this->wait_submitted_frame(serial, "render_frame_to_external: submit", true)
    );
  }
  this->frame_index_ = (this->frame_index_ + 1) % kMaxFramesInFlight;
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
