#pragma once

#include <vulkan/vulkan.hpp>
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/pass.hpp"

namespace hierro {

class RenderGraph {
public:
  RenderGraph(Renderer* renderer) : renderer(renderer) {}

  static std::unique_ptr<RenderGraph> init(Renderer* renderer);

  Pass* add_pass(std::string&& name);
  void add_texture(std::string&& name, vk::ImageCreateInfo image_info);
  void add_buffer(std::string&& name, vk::BufferCreateInfo buffer_info);

  absl::Status compile();
  absl::Status execute(vk::raii::CommandBuffer& command_buffer, Context* ctx);

private:
  Renderer* renderer;
  std::vector<std::unique_ptr<Pass>> passes;
  std::vector<Pass*> compiled_passes;
  std::unordered_map<std::string, vk::ImageCreateInfo> image_infos;
  std::unordered_map<std::string, vk::BufferCreateInfo> buffer_infos;
  std::unordered_map<std::string, std::unique_ptr<Image>> images;
  std::unordered_map<std::string, std::unique_ptr<Buffer>> buffers;

  struct ImageTracingState {
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eNone;
    vk::AccessFlags2 access = vk::AccessFlagBits2::eNone;
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
  };
  std::unordered_map<std::string, ImageTracingState> current_image_states;
};

} // namespace hierro
