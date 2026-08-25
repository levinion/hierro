#pragma once

#include <map>
#include <vulkan/vulkan.hpp>
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/pass.hpp"
#include "hierro/renderer/resource_manager.hpp"

namespace hierro {

class RenderGraph {
public:
  RenderGraph(Renderer* renderer) : renderer(renderer) {}

  static std::unique_ptr<RenderGraph> init(Renderer* renderer);

  Pass* add_pass(std::string&& name);
  ImageId add_texture(vk::ImageCreateInfo image_info);
  BufferId add_buffer(vk::BufferCreateInfo buffer_info);

  // wrappers to avoid filling VkImageCreateInfo manually
  ImageId add_color_target(
    vk::Format format = vk::Format::eUndefined,
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1
  );
  ImageId add_depth_target(
    vk::Format format = vk::Format::eD32Sfloat,
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1
  );
  bool has_image(ImageId id) const;
  void clear(); // reset passes, keep allocated images/buffers for reuse

  absl::Status compile();
  absl::Status execute(vk::raii::CommandBuffer& command_buffer, Context* ctx);

private:
  Renderer* renderer;
  std::vector<std::unique_ptr<Pass>> passes;
  std::vector<Pass*> compiled_passes;
  std::unordered_map<ImageId, vk::ImageCreateInfo> image_infos;
  std::unordered_map<BufferId, vk::BufferCreateInfo> buffer_infos;
  std::unordered_map<ImageId, std::unique_ptr<Image>> images;
  std::unordered_map<BufferId, std::unique_ptr<Buffer>> buffers;
  uint32_t next_image_id = 1; // 0 reserved for SWAPCHAIN_ID
  uint32_t next_buffer_id = 1;

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  };

  std::unordered_map<ImageId, ImageTracingState> current_image_states;
  std::map<vk::Image, ImageTracingState> swapchain_states; // per swapchain image
};

} // namespace hierro
