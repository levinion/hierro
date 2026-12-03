#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vulkan/vulkan.hpp>
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/types.hpp"

namespace hierro {

class Texture;

class RenderGraph {
public:
  RenderGraph(Renderer& renderer_) : renderer_(&renderer_) {}

  // RAW/WAR/WAW hazards retain declaration order unless after() overrides it;
  // an unpaired first read refers to initial or previous-frame contents.
  Pass& add_pass(std::string name);
  ImageId add_target(vk::Format format, vk::ImageUsageFlags usage);
  ImageId add_color_target(Format format = Format::eUndefined);
  ImageId add_storage_target(Format format = Format::eR16G16B16A16F);
  // Fixed-size target; unaffected by canvas resize.
  ImageId add_storage_target(Format format, hierro::Extent2D extent);
  ImageId add_depth_target(Format format = Format::eD32Sfloat);

  // Borrows a texture; writes are unsupported.
  ImageId add_texture(std::string_view name, Texture& texture);

  bool is_initialized(ImageId id) const;

  std::string describe(ImageId id) const;

private:
  friend class Renderer;
  friend class Pass;
  friend class TransferManager;

  void invalidate_schedule() {
    this->schedule_dirty_ = true;
  }

  void reset_swapchain_states() {
    this->swapchain_states_.clear();
  }

  void mark_initialized(Pass* pass) {
    for (auto id : pass->image_writes_) {
      if (id != SWAPCHAIN_ID) {
        this->initialized_images_.insert(id);
      }
    }
  }

  hierro::Status compile();
  hierro::Status ensure_schedule();
  hierro::Status execute(vk::raii::CommandBuffer& command_buffer, Image* swapchain_image);

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  };

  struct RegisteredImage {
    std::string name;
    vk::ImageCreateInfo info; // owned target or borrowed format/usage
    std::unique_ptr<Image> owned;
    Image* borrowed = nullptr;
    Texture* texture = nullptr;
    std::optional<ImageTracingState> initial_state;
    bool fixed_extent = false;
  };

  Renderer* renderer_;
  std::vector<std::unique_ptr<Pass>> passes_;
  std::vector<Pass*> scheduled_passes_;
  bool schedule_dirty_ = true;
  std::unordered_map<ImageId, RegisteredImage> registered_;
  uint32_t next_image_id_ = 1;

  // compile() may leave image null; execute() supplies the actual handle.
  static std::optional<vk::ImageMemoryBarrier2> transition_barrier(
    const ImageTracingState& cur,
    const ImageTracingState& exp,
    vk::Image image,
    vk::ImageSubresourceRange range,
    vk::PipelineStageFlags2 fallback_src_stage
  );

  RegisteredImage* find(ImageId id);
  const RegisteredImage* find(ImageId id) const;
  Image* image_of(ImageId id);

  std::unordered_map<ImageId, ImageTracingState> current_image_states_;
  std::map<vk::Image, ImageTracingState> swapchain_states_;
  std::unordered_set<ImageId> initialized_images_;

  ImageId register_owned(vk::ImageCreateInfo image_info);
};

} // namespace hierro
