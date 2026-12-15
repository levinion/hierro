#pragma once

#include "hierro/render/vulkan/image.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/render_graph.hpp"
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <vulkan/vulkan.hpp>

namespace hierro {

class Buffer;
class Renderer;
class Texture;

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
  };

  struct BufferTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
  };

  struct FramePlan {
    struct PassPlan {
      Pass* pass = nullptr;
      hierro::Extent2D extent;
      std::vector<vk::ImageMemoryBarrier2> image_barriers;
      std::vector<vk::BufferMemoryBarrier2> buffer_barriers;
    };

    std::vector<PassPlan> passes;
    std::optional<vk::ImageMemoryBarrier2> present_barrier;
    std::optional<vk::ImageMemoryBarrier2> swapchain_acquire_barrier;
    std::unordered_map<ImageId, ImageTracingState> next_image_states;
    std::unordered_map<BufferId, BufferTracingState> next_buffer_states;
    std::map<vk::Image, ImageTracingState> next_swapchain_states;
    std::unordered_set<ImageId> next_initialized_images;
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
  }

  void reset_swapchain_states() {
    this->swapchain_states_.clear();
  }

  Pass& add_pass(std::string name);
  Pass* find_pass(std::string_view name);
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
  void bind_image(std::string_view name, ImageId id);
  std::optional<ImageId> find_image(std::string_view name) const;
  std::vector<RenderGraph::NamedImageEntry> named_images() const;
  void bind_buffer(std::string_view name, BufferId id);
  std::optional<BufferId> find_buffer(std::string_view name) const;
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
  hierro::StatusOr<FramePlan>
  build_frame_plan(Image* swapchain_image, const RenderGraphExternalTarget* external = nullptr);
  hierro::StatusOr<hierro::Extent2D> resolve_pass_extent(
    const Pass& pass,
    const std::unordered_map<ImageId, Image*>& table,
    hierro::Extent2D fallback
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
  RegisteredBuffer* find_buffer(BufferId id);
  const RegisteredBuffer* find_buffer(BufferId id) const;
  Image* image_of(ImageId id);

  Renderer* renderer_;
  std::vector<std::unique_ptr<Pass>> passes_;
  std::vector<Pass*> scheduled_passes_;
  bool schedule_dirty_ = true;
  std::unordered_map<ImageId, RegisteredImage> registered_;
  uint32_t next_image_id_ = 1;
  std::unordered_map<ImageId, ImageTracingState> current_image_states_;
  std::map<vk::Image, ImageTracingState> swapchain_states_;
  std::unordered_set<ImageId> initialized_images_;
  std::unordered_map<BufferId, RegisteredBuffer> registered_buffers_;
  uint32_t next_buffer_id_ = 1;
  std::unordered_map<BufferId, BufferTracingState> current_buffer_states_;
  std::unordered_set<ImageId> exported_images_;
  std::unordered_set<BufferId> exported_buffers_;
  std::unordered_map<std::string, ImageId> named_images_;
  std::unordered_map<std::string, BufferId> named_buffers_;
  std::vector<std::string> diagnostics_;
  std::vector<RenderGraph::PassInfo> pass_infos_;

  ImageId register_owned(vk::ImageCreateInfo image_info);
};

struct RenderGraphInternal {
  static RenderGraph::Impl& get(RenderGraph& graph);
  static const RenderGraph::Impl& get(const RenderGraph& graph);
};

} // namespace hierro
