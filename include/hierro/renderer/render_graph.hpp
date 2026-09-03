#pragma once

#include <map>
#include <vulkan/vulkan.hpp>
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include "hierro/types.hpp"

namespace hierro {

class RenderGraph {
public:
  RenderGraph(Renderer* renderer_) : renderer(renderer_) {}

  static std::unique_ptr<RenderGraph> init(Renderer* renderer);

  Pass& add_pass(std::string name);
  // no-samples overloads inherit renderer MSAA; pass e1 explicitly to opt out
  ImageId add_color_target(Format format = Format::eUndefined);
  ImageId add_color_target(Format format, Samples samples);
  ImageId add_depth_target(Format format = Format::eD32Sfloat);
  ImageId add_depth_target(Format format, Samples samples);

  void reset_swapchain_states() {
    this->swapchain_states.clear();
    this->current_image_states[SWAPCHAIN_ID] = {};
  }

  absl::Status compile();
  absl::Status execute(vk::raii::CommandBuffer& command_buffer, Image* swapchain_image);

  friend class Renderer;

private:
  Renderer* renderer;
  std::vector<std::unique_ptr<Pass>> passes;
  std::vector<Pass*> compiled_passes;
  std::unordered_map<ImageId, vk::ImageCreateInfo> image_infos;
  std::unordered_map<ImageId, std::unique_ptr<Image>> images;
  uint32_t next_image_id = 1; // 0 reserved for SWAPCHAIN_ID

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  };

  std::unordered_map<ImageId, ImageTracingState> current_image_states;
  std::map<vk::Image, ImageTracingState>
    swapchain_states;

  ImageId add_texture(vk::ImageCreateInfo image_info);
};

} // namespace hierro
