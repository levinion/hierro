#pragma once

#include "hierro/render/vulkan/resource/image.hpp"
#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/rhi/render_graph.hpp"
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace hierro {

class Buffer;
class Renderer;
class Texture;

struct AliasedAllocationBlock {
  std::shared_ptr<Allocator> allocator;
  VmaAllocation allocation = nullptr;
  VkDeviceSize bytes = 0;

  AliasedAllocationBlock() = default;
  AliasedAllocationBlock(const AliasedAllocationBlock&) = delete;
  AliasedAllocationBlock& operator=(const AliasedAllocationBlock&) = delete;

  ~AliasedAllocationBlock() {
    if (this->allocation && this->allocator) {
      vmaFreeMemory(this->allocator->allocator, this->allocation);
    }
  }
};

struct RenderGraphExternalTarget {
  Extent2D extent {};
  std::optional<vk::Rect2D> render_area {};
  vk::ImageLayout initial_layout = vk::ImageLayout::eUndefined;
  vk::ImageLayout final_layout = vk::ImageLayout::eGeneral;
  uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
};

struct RenderGraph::Impl {
  explicit Impl(Renderer& renderer) : renderer_(&renderer) {}

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
    vk::PipelineStageFlags2 last_write_stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 last_write_access = vk::AccessFlagBits2::eNone;
  };

  struct BufferTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::PipelineStageFlags2 last_write_stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 last_write_access = vk::AccessFlagBits2::eNone;
  };

  struct FramePlan {
    struct PassPlan {
      Pass* pass = nullptr;
      hierro::Extent2D extent;
      std::vector<vk::ImageMemoryBarrier2> image_barriers;
      std::vector<vk::BufferMemoryBarrier2> buffer_barriers;
      std::vector<vk::MemoryBarrier2> memory_barriers;
    };

    std::vector<PassPlan> passes;
    std::optional<vk::ImageMemoryBarrier2> present_barrier;
    std::optional<vk::ImageMemoryBarrier2> swapchain_acquire_barrier;
    std::vector<ImageTracingState> next_image_states;
    std::vector<BufferTracingState> next_buffer_states;
    std::vector<std::pair<vk::Image, ImageTracingState>> next_swapchain_states;
    std::vector<uint8_t> next_initialized_images;
  };

  struct FramePlanCacheEntry {
    // Frame-input key.
    vk::Image swapchain_image = nullptr;
    hierro::Extent2D extent {};
    hierro::Extent2D render_extent {};
    bool external = false;
    vk::ImageLayout external_initial_layout = vk::ImageLayout::eUndefined;
    vk::ImageLayout external_final_layout = vk::ImageLayout::eGeneral;
    uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
    // Entry states the plan was compiled from.
    std::vector<ImageTracingState> entry_image_states;
    std::vector<BufferTracingState> entry_buffer_states;
    ImageTracingState entry_swapchain_state {};
    std::vector<uint8_t> entry_initialized_images;
    // Compiled plan.
    FramePlan plan;
  };

  struct RegisteredImage {
    std::string name;
    vk::ImageCreateInfo info;
    std::unique_ptr<Image> owned;
    Image* borrowed = nullptr;
    Texture* texture = nullptr;
    std::optional<ImageTracingState> initial_state;
    bool fixed_extent = false;
    uint32_t extent_divisor = 1;
    SampleCount samples = SampleCount::e1;
    bool aliased = false;
    int32_t alias_first_pass = -1;
    int32_t alias_last_pass = -1;
    uint32_t alias_slot = UINT32_MAX;
    ImageId alias_predecessor = ImageId{};
  };

  struct RegisteredBuffer {
    std::string name;
    vk::Buffer buffer = nullptr;
    vk::DeviceSize size = 0;
    Buffer* borrowed = nullptr;
    BufferTracingState initial_state {
      vk::PipelineStageFlagBits2::eAllCommands | vk::PipelineStageFlagBits2::eHost,
      vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite
        | vk::AccessFlagBits2::eHostWrite,
    };
  };

  void invalidate_schedule() {
    this->schedule_dirty_ = true;
    this->alias_plan_dirty_ = true;
    this->clear_frame_plan_cache();
  }

  void clear_frame_plan_cache() {
    this->frame_plan_cache_.clear();
  }

  // Rebuilds shared-memory alias blocks for transient graph images. All
  // previously aliased images/blocks must already have been retired.
  hierro::Status rebuild_alias_plan();
  void retire_alias_plan();

  void reset_swapchain_states() {
    this->swapchain_states_.clear();
    this->headless_swapchain_initialized_ = false;
    this->clear_frame_plan_cache();
  }

  hierro::Extent2D render_extent() const;
  hierro::Extent2D resolve_render_extent(hierro::Extent2D display_ext) const;

  Pass& add_pass(std::string name);
  Pass* pass(PassId id);
  const Pass* pass(PassId id) const;
  ImageId add_target(vk::Format format, vk::ImageUsageFlags usage);
  ImageId add_color_target(Format format = Format::eUndefined);
  ImageId add_color_target(Format format, hierro::Extent2D extent);
  ImageId add_color_target(Format format, SampleCount samples);
  ImageId add_depth_target(Format format, SampleCount samples);
  ImageId add_color_target_scaled(Format format, uint32_t divisor);
  ImageId add_storage_target(Format format = Format::eR16G16B16A16F);
  ImageId add_storage_target_scaled(Format format, uint32_t divisor);
  ImageId add_storage_target(Format format, hierro::Extent2D extent);
  ImageId add_depth_target(Format format = Format::eD32Sfloat);
  ImageId add_depth_target(Format format, hierro::Extent2D extent);
  ImageId add_texture(std::string_view name, Texture& texture);
  BufferId add_buffer(std::string_view name, Buffer& buffer);
  void set_debug_name(ImageId id, std::string_view name);
  void set_debug_name(BufferId id, std::string_view name);
  std::vector<RenderGraph::DebugImageEntry> debug_images() const;
  std::optional<hierro::Extent2D> image_extent(ImageId id) const;
  Format image_format(ImageId id) const;
  SampleCount image_samples(ImageId id) const;
  void export_image(ImageId id);
  void export_buffer(BufferId id);
  bool is_initialized(ImageId id) const;
  std::string describe(ImageId id) const;
  std::string describe(BufferId id) const;

  hierro::Status ensure_schedule();
  hierro::Status execute(
    vk::raii::CommandBuffer& command_buffer,
    Image* swapchain_image,
    const RenderGraphExternalTarget* external = nullptr,
    const std::function<hierro::Status(vk::CommandBuffer)>& pre_record = {},
    const std::function<hierro::Status(vk::CommandBuffer)>& post_record = {}
  );
  hierro::Status
  build_frame_plan(Image* swapchain_image, const RenderGraphExternalTarget* external = nullptr);
  hierro::StatusOr<hierro::Extent2D> resolve_pass_extent(
    const Pass& pass,
    std::span<Image*> table,
    hierro::Extent2D display_extent,
    hierro::Extent2D render_extent
  ) const;

  static std::optional<vk::ImageMemoryBarrier2> transition_barrier(
    const ImageTracingState& cur,
    const ImageTracingState& exp,
    vk::Image image,
    vk::ImageSubresourceRange range,
    vk::PipelineStageFlags2 fallback_src_stage
  );

  RegisteredImage* find(ImageId id);
  const RegisteredImage* find(ImageId id) const;
  RegisteredBuffer* buffer_entry(BufferId id);
  const RegisteredBuffer* buffer_entry(BufferId id) const;
  Image* image_of(ImageId id);

  Renderer* renderer_;
  std::vector<std::unique_ptr<Pass>> passes_;
  std::vector<Pass*> scheduled_passes_;
  bool schedule_dirty_ = true;
  bool alias_plan_dirty_ = true;
  bool has_external_roots_ = false;
  size_t aliased_image_count_ = 0;
  size_t transient_memory_bytes_ = 0;
  // Declared before registered_ so images are destroyed before their shared
  // memory blocks during RenderGraph teardown.
  std::vector<std::unique_ptr<AliasedAllocationBlock>> aliased_blocks_;
  std::vector<ImageId> alias_slot_last_;
  std::vector<std::optional<RegisteredImage>> registered_;
  uint32_t next_image_id_ = 1;
  std::vector<ImageTracingState> current_image_states_;
  std::vector<std::pair<vk::Image, ImageTracingState>> swapchain_states_;
  bool headless_swapchain_initialized_ = false;
  std::vector<uint8_t> initialized_images_;
  std::vector<std::optional<RegisteredBuffer>> registered_buffers_;
  uint32_t next_buffer_id_ = 1;
  std::vector<BufferTracingState> current_buffer_states_;
  std::vector<uint8_t> exported_images_;
  std::vector<uint8_t> exported_buffers_;
  std::vector<uint8_t> active_initialized_scratch_;
  std::vector<ImageId> resolve_targets_scratch_;
  std::vector<std::pair<ImageId, ImageTracingState>> expected_images_scratch_;
  std::vector<std::pair<BufferId, BufferTracingState>> expected_buffers_scratch_;
  FramePlan frame_plan_;
  std::vector<FramePlanCacheEntry> frame_plan_cache_;
  uint64_t plan_compile_count_ = 0;
  bool last_frame_used_cached_plan_ = false;
  std::optional<hierro::Extent2D> last_frame_extent_;
  std::optional<hierro::Extent2D> last_frame_render_extent_;
  std::optional<hierro::Extent2D> render_extent_;
  float render_scale_ = 1.0f;
  std::vector<Image*> image_table_;
  std::vector<std::string> diagnostics_;
  std::vector<RenderGraph::PassInfo> pass_infos_;

  ImageId register_owned(vk::ImageCreateInfo image_info);
};

struct RenderGraphInternal {
  static RenderGraph::Impl& get(RenderGraph& graph);
  static const RenderGraph::Impl& get(const RenderGraph& graph);
};

} // namespace hierro
