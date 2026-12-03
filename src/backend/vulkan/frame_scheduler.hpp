#pragma once

#include "backend/vulkan/buffer_internal.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/swapchain.hpp"
#include "hierro/renderer/canvas.hpp"
#include "hierro/status.hpp"
#include "hierro/types.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class RenderGraph;

// Owns frame pacing, swapchain presentation and per-frame transient uploads.
class FrameScheduler {
public:
  FrameScheduler(GpuContext& gpu, Canvas& canvas);
  ~FrameScheduler();

  hierro::Status init();
  hierro::Status render_frame(RenderGraph& graph);
  hierro::Status recreate_swapchain(RenderGraph& graph);
  hierro::StatusOr<GpuAddress> alloc_transient(const void* data, size_t size, size_t align);

  bool has_surface() const;
  Swapchain* swapchain() const;
  void wait_idle();
  void reset_swapchain();

private:
  hierro::Status begin_frame(std::string_view what);
  hierro::Status present_frame(RenderGraph& graph);
  hierro::Status render_once(RenderGraph& graph);
  hierro::Status create_command_pool();
  hierro::Status create_command_buffers();
  hierro::Status create_sync_objects();
  void mark_unusable(std::string_view reason);

  GpuContext* gpu_;
  Canvas* canvas_;
  std::unique_ptr<Swapchain> swapchain_;

  vk::raii::CommandPool command_pool_ = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers_;
  std::vector<vk::raii::Semaphore> present_complete_semaphores_;
  std::vector<vk::raii::Semaphore> render_finished_semaphores_;
  std::vector<vk::raii::Fence> in_flight_fences_;
  std::vector<VkFence> images_in_flight_;

  uint32_t frame_index_ = 0;
  bool unusable_ = false;
  std::string unusable_reason_;

  std::vector<std::unique_ptr<BufferInternal>> transient_buffers_;
  std::vector<size_t> transient_offsets_;
};

} // namespace hierro
