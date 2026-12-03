#pragma once

#include "backend/vulkan/buffer_internal.hpp"
#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/frame_scheduler.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "backend/vulkan/pass_internal.hpp"
#include "backend/vulkan/render_graph_internal.hpp"
#include "backend/vulkan/swapchain.hpp"
#include "backend/vulkan/transfer_manager.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/resource_manager.hpp"
#include <string>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class Image;

struct Renderer::Impl {
  struct DescriptorCache {
    std::unordered_map<ImageId, uint32_t> sampled;
    std::unordered_map<ImageId, uint32_t> storage;
  };

  std::unique_ptr<GpuContext> gpu;
  std::unique_ptr<DescriptorBackend> descriptors;
  std::unique_ptr<TransferManager> transfer;
  std::unique_ptr<FrameScheduler> scheduler;
  std::unique_ptr<RenderGraph> graph;
  std::unique_ptr<ResourceManager> resources;
  DescriptorCache descriptor_cache;

  std::unordered_map<std::string, std::unique_ptr<Pipeline>> pipelines;
};

struct RendererInternal {
  static Renderer::Impl& get(Renderer& renderer);
  static const Renderer::Impl& get(const Renderer& renderer);

  static GpuContext& gpu(Renderer& renderer);
  static DescriptorBackend& descriptors(Renderer& renderer);
  static TransferManager& transfer(Renderer& renderer);
  static FrameScheduler& scheduler(Renderer& renderer);
  static RenderGraph& graph(Renderer& renderer);
  static vk::Format color_format(Renderer& renderer);

  static hierro::Status refresh_desc(Renderer& renderer, ImageId id, const Image& image);
  static hierro::StatusOr<uint32_t> get_desc(Renderer& renderer, ImageId id, bool storage);
  static hierro::StatusOr<Pipeline*> create_pipeline(Renderer& renderer, PipelineDesc desc);
  static hierro::StatusOr<Pipeline*> create_pipeline_for_pass(
    Renderer& renderer,
    Pass& pass,
    const std::filesystem::path& shader,
    GraphicsPipelineState state
  );
  static void push_data(
    Renderer& renderer,
    vk::raii::CommandBuffer& command_buffer,
    const void* data,
    size_t size
  );
  static void on_bind_pipeline(
    Renderer& renderer,
    vk::raii::CommandBuffer& command_buffer,
    vk::PipelineBindPoint bind_point
  );
  static hierro::StatusOr<uint32_t> get_sampler(Renderer& renderer, Sampler sampler);
  static hierro::StatusOr<SampledImage> sampled(Renderer& renderer, ImageId id);
  static hierro::StatusOr<uint32_t> storage(Renderer& renderer, ImageId id);
  static hierro::StatusOr<GpuAddress>
  alloc_transient(Renderer& renderer, const void* data, size_t size, size_t align);
  static void invalidate_graph(Renderer& renderer);
  static hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(Renderer& renderer, const std::vector<char>& code);
};

} // namespace hierro
