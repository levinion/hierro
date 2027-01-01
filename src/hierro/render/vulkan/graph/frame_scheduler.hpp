#pragma once

#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/device/swapchain.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/core/base/function.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

inline constexpr uint32_t kMaxFramesInFlight = 3;

class Image;
class RenderGraph;
class TransferManager;

struct ExternalRenderTarget {
  vk::Image image {};
  vk::ImageView image_view {};
  vk::Format format = vk::Format::eB8G8R8A8Unorm;
  Extent2D extent {};
  std::optional<vk::Rect2D> render_area {};
  vk::ImageLayout initial_layout = vk::ImageLayout::eUndefined;
  vk::ImageLayout final_layout = vk::ImageLayout::eGeneral;
  uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
  std::function<hierro::Status(vk::CommandBuffer)> pre_render {};
};

struct ExternalRenderSync {
  std::span<const vk::SemaphoreSubmitInfo> wait_semaphores {};
  std::span<const vk::SemaphoreSubmitInfo> signal_semaphores {};
  bool wait_idle = false;
  std::function<hierro::Status(vk::CommandBuffer)> pre_render {};
  // Recorded before pre_render and before the render graph executes.
  std::span<const vk::ImageMemoryBarrier2> image_barriers {};
  // Recorded after the graph finishes and the external target reaches its
  // final layout, before the command buffer ends. Returning an error aborts
  // the frame without submitting.
  std::function<hierro::Status(vk::CommandBuffer)> post_render {};
  // Receives the monotonic submit serial once submission succeeds.
  uint64_t* out_submit_serial = nullptr;
};

// Owns frame pacing, swapchain presentation and per-frame transient uploads.
class FrameScheduler {
public:
  explicit FrameScheduler(GpuContext& gpu);
  ~FrameScheduler();

  hierro::Status init();
  void set_transfer(TransferManager* transfer) {
    this->transfer_ = transfer;
  }
  hierro::Status enable_occlusion_queries(uint32_t capacity);
  uint32_t occlusion_query_capacity() const;
  const OcclusionQueryResults& occlusion_results() const;
  uint64_t current_occlusion_generation() const;
  hierro::Status begin_occlusion_query(uint32_t query_index);
  hierro::Status end_occlusion_query(uint32_t query_index);
  void reset_occlusion_queries(vk::raii::CommandBuffer& cb);
  bool gpu_timings_supported() const;
  const std::vector<PassTiming>& pass_timings() const;
  float total_gpu_ms() const;
  RenderCpuTimings cpu_timings() const;
  float gpu_frame_ms() const;
  void reset_gpu_timings(vk::raii::CommandBuffer& cb);
  void write_gpu_frame_start(vk::raii::CommandBuffer& cb);
  void write_gpu_frame_end(vk::raii::CommandBuffer& cb);
  uint32_t begin_gpu_pass(
    vk::raii::CommandBuffer& cb,
    std::string_view name,
    bool compute = false,
    bool transfer = false
  );
  void end_gpu_pass(
    vk::raii::CommandBuffer& cb,
    uint32_t index,
    bool compute = false,
    bool transfer = false
  );
  void finish_gpu_timings();
  hierro::Status render_frame(RenderGraph& graph);
  hierro::Status render_frame_to_external(
    RenderGraph& graph,
    const ExternalRenderTarget& target,
    const ExternalRenderSync& sync = {}
  );
  hierro::Status recreate_swapchain(RenderGraph& graph);
  hierro::Status recreate_headless_output();
  Image* headless_output() const;
  void set_initial_present_mode(PresentMode mode);
  PresentMode present_mode() const;
  hierro::Status set_present_mode(PresentMode mode, RenderGraph& graph);
  hierro::StatusOr<GpuAddress> alloc_transient(const void* data, size_t size, size_t align);

  bool has_surface() const;
  Swapchain* swapchain() const;
  void wait_idle();
  void reset_swapchain();

  template<typename F>
  void defer_release(F&& fn) {
    // During recording, the resource can only be referenced by the command
    // buffer being built, so waiting that slot's fence at the next begin_frame
    // is sufficient. Outside recording, queue against the most recently
    // submitted frame: its fence (and every earlier submission) must pass
    // before the resource is released.
    const uint32_t slot = this->recording_ || this->last_submitted_frame_ < 0
      ? this->frame_index_
      : static_cast<uint32_t>(this->last_submitted_frame_);
    this->deferred_deletions_[slot].emplace_back(
      MoveOnlyFunction<void()>(std::forward<F>(fn))
    );
  }

  void flush_frame_deletions(uint32_t slot);
  void flush_all_deletions();

  // Timeline-backed deferred release. Every queue submission made by
  // present_frame()/render_once()/render_frame_to_external() signals the
  // timeline semaphore with the next monotonic serial (starting from 1).
  uint64_t last_submitted_serial() const;
  // The serial the next submission will be assigned.
  uint64_t next_submit_serial() const;
  // Queues `action` to run once `serial` has completed on the GPU (serial 0
  // is already complete). Entries run from collect_released(), which
  // begin_frame() calls automatically; anything left runs on destruction.
  void defer_release_at(uint64_t serial, MoveOnlyFunction<void()> action);
  // Moves every entry whose serial has completed into a local list before
  // invoking any of them (so callbacks may re-enter defer_release_at), then
  // repeats until no completed entries remain. Returns how many ran.
  size_t collect_released();
  size_t pending_release_count() const;
  bool has_pending_releases() const;
  // Waits (up to `timeout_ns`) for `serial` via the timeline semaphore,
  // collecting released entries on success. A timeout collects nothing.
  hierro::Status wait_serial(uint64_t serial, uint64_t timeout_ns);

private:
  struct TimelineRelease {
    uint64_t serial = 0;
    MoveOnlyFunction<void()> action;
  };

  hierro::Status create_timeline_semaphore();
  bool has_timeline_semaphore() const;
  uint64_t completed_serial() const;
  void note_submitted_serial(uint64_t serial, uint32_t slot);
  std::optional<vk::SemaphoreSubmitInfo> timeline_signal_info(uint64_t serial) const;
  // Assembles and submits the current frame's command buffer with optional
  // wait/signal semaphores plus the timeline signal for the next serial.
  // Records the serial (including fence-based fallback tracking) and marks the
  // scheduler unusable on submit failure.
  hierro::StatusOr<uint64_t> submit_frame_commands(
    std::string_view failure_message,
    std::span<const vk::SemaphoreSubmitInfo> wait_semaphores,
    std::span<const vk::SemaphoreSubmitInfo> signal_semaphores
  );
  hierro::Status ensure_usable() const;
  hierro::StatusOr<uint64_t> reset_fence_and_submit(
    std::string_view failure_message,
    std::span<const vk::SemaphoreSubmitInfo> wait_semaphores,
    std::span<const vk::SemaphoreSubmitInfo> signal_semaphores,
    std::vector<std::unique_ptr<BufferInternal>>& retired_stagings
  );
  hierro::Status wait_submitted_frame(
    uint64_t serial,
    std::string_view what,
    bool collect_timeline_releases
  );
  void drain_timeline_releases();
  hierro::Status begin_frame(std::string_view what);
  hierro::Status present_frame(RenderGraph& graph);
  hierro::Status render_once(RenderGraph& graph);
  hierro::Status create_command_pool();
  hierro::Status create_command_buffers();
  hierro::Status create_sync_objects();
  void mark_unusable(std::string_view reason);
  void collect_occlusion_results(uint32_t slot);
  void collect_gpu_timings(uint32_t slot);
  void update_cpu_timings(float wait_ms, float record_ms, float submit_ms, float present_ms);

  GpuContext* gpu_;
  TransferManager* transfer_ = nullptr;
  std::unique_ptr<Swapchain> swapchain_;
  std::unique_ptr<Image> headless_output_;

  vk::raii::CommandPool command_pool_ = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers_;
  std::vector<vk::raii::Semaphore> present_complete_semaphores_;
  std::vector<vk::raii::Semaphore> render_finished_semaphores_;
  std::vector<vk::raii::Fence> in_flight_fences_;
  std::vector<VkFence> images_in_flight_;

  vk::raii::Semaphore timeline_semaphore_ = nullptr;
  uint64_t next_submit_serial_ = 1;
  uint64_t last_submitted_serial_ = 0;
  // Highest serial known complete from fence waits or timeline queries;
  // returned if no timeline semaphore exists or a counter query fails.
  mutable uint64_t fallback_completed_serial_ = 0;
  std::array<uint64_t, kMaxFramesInFlight> submitted_serials_ {};
  std::vector<TimelineRelease> timeline_releases_;

  PresentMode present_mode_ = PresentMode::eFifo;
  uint32_t frame_index_ = 0;
  int last_submitted_frame_ = -1;
  bool recording_ = false;
  bool unusable_ = false;
  std::string unusable_reason_;

  std::vector<std::unique_ptr<BufferInternal>> transient_buffers_;
  std::vector<size_t> transient_offsets_;
  std::array<std::vector<MoveOnlyFunction<void()>>, kMaxFramesInFlight> deferred_deletions_;

  uint32_t occlusion_capacity_ = 0;
  std::vector<vk::raii::QueryPool> occlusion_pools_;
  std::array<uint32_t, kMaxFramesInFlight> submitted_count_ {};
  std::array<uint64_t, kMaxFramesInFlight> submitted_generation_ {};
  std::vector<uint8_t> query_active_;
  uint64_t current_generation_ = 0;
  OcclusionQueryResults occlusion_results_;

  static constexpr uint32_t kTimestampCapacity = 128;
  static constexpr uint32_t kFrameStartQuery = kTimestampCapacity - 2;
  static constexpr uint32_t kFrameEndQuery = kTimestampCapacity - 1;
  std::vector<vk::raii::QueryPool> timestamp_pools_;
  std::array<bool, kMaxFramesInFlight> submitted_frame_ {};
  std::array<uint32_t, kMaxFramesInFlight> submitted_timestamp_count_ {};
  std::array<std::vector<std::string>, kMaxFramesInFlight> submitted_pass_names_;
  std::vector<std::string> current_pass_names_;
  uint32_t current_pass_count_ = 0;
  std::vector<PassTiming> pass_timings_;
  float total_gpu_ms_ = 0.f;
  float gpu_frame_ms_ = 0.f;
  RenderCpuTimings cpu_timings_ {};
  bool cpu_timings_initialized_ = false;
};

} // namespace hierro
