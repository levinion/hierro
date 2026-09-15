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

  static std::unique_ptr<RenderGraph> init(Renderer& renderer_);

  Pass& add_pass(std::string name);
  // Owned image at the renderer's extent, with the given format and usage.
  ImageId add_target(vk::Format format, vk::ImageUsageFlags usage);
  ImageId add_color_target(Format format = Format::eUndefined);
  // UAV-capable, still sampled and readable back.
  ImageId add_storage_target(Format format = Format::eR16G16B16A16F);
  // Same, but at a fixed extent instead of the canvas/render extent (env
  // probes, irradiance maps, LUTs). Never resized by execute().
  ImageId add_storage_target(Format format, hierro::Extent2D extent);
  ImageId add_depth_target(Format format = Format::eD32Sfloat);

  // Borrows a texture owned by ResourceManager. The graph never destroys it,
  // never reallocates it, and rejects write() to it (read-only).
  ImageId add_texture(std::string_view name, Texture& texture);

  void reset_swapchain_states() {
    this->swapchain_states_.clear();
  }

  // True once a pass has actually written the image. Set in execute()
  // after the pass body, never from compile().
  bool is_initialized(ImageId id) const;

  void mark_initialized(Pass* pass) {
    for (auto id : pass->image_writes_) {
      if (id != SWAPCHAIN_ID) {
        this->initialized_images_.insert(id);
      }
    }
  }

  // Human-readable name for error messages: "albedo(id=3)", "swapchain".
  std::string describe(ImageId id) const;

  hierro::Status compile();
  // nullptr swapchain_image selects the offscreen path (passes touching
  // SWAPCHAIN_ID then fail instead of crashing).
  hierro::Status execute(vk::raii::CommandBuffer& command_buffer, Image* swapchain_image);

  friend class Renderer;

private:
  struct RegisteredImage {
    std::string name;
    vk::ImageCreateInfo info; // owned targets (and format for borrowed)
    std::unique_ptr<Image> owned; // graph-owned target
    Image* borrowed = nullptr; // imported texture: not owned
    Texture* texture = nullptr; // imported texture: sampler source
    bool fixed_extent = false;
  };

  Renderer* renderer_;
  std::vector<std::unique_ptr<Pass>> passes_;
  std::vector<Pass*> compiled_passes_;
  std::unordered_map<ImageId, RegisteredImage> registered_;
  uint32_t next_image_id_ = 1;

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  };

  // Shared by compile() (graph images) and execute() (swapchain images).
  // Returns nullopt when `cur` already satisfies `exp` (same layout, no
  // RAW/WAR/WAW hazard). `image` may be null in compile(); execute() fills
  // it in from the pass's stored barrier.
  static std::optional<vk::ImageMemoryBarrier2> transition_barrier(
    const ImageTracingState& cur,
    const ImageTracingState& exp,
    vk::Image image,
    vk::ImageAspectFlags aspect,
    vk::PipelineStageFlags2 fallback_src_stage
  );

  RegisteredImage* find(ImageId id);
  const RegisteredImage* find(ImageId id) const;
  // Owned or borrowed image, nullptr when unknown.
  Image* image_of(ImageId id);

  std::unordered_map<ImageId, ImageTracingState> current_image_states_;
  std::map<vk::Image, ImageTracingState> swapchain_states_;
  std::unordered_set<ImageId> initialized_images_;

  ImageId register_owned(vk::ImageCreateInfo image_info);
};

} // namespace hierro
