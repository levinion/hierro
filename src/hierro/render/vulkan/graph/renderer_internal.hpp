#pragma once

#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/vulkan/resource/descriptor_backend.hpp"
#include "hierro/render/vulkan/graph/frame_scheduler.hpp"
#include "hierro/render/vulkan/device/gpu_context.hpp"
#include "hierro/render/vulkan/graph/render_graph_internal.hpp"
#include "hierro/render/vulkan/device/swapchain.hpp"
#include "hierro/render/vulkan/resource/transfer_manager.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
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

  struct CachedPipeline {
    PipelineDesc desc;
    std::filesystem::path resolved_spv;
    std::filesystem::file_time_type mtime {};
    bool disk_present = false;
    std::unique_ptr<Pipeline> pipeline;
  };

  std::unordered_map<std::string, CachedPipeline> pipelines;
};

struct RendererInternal {
  static Renderer::Impl& get(Renderer& renderer);
  static const Renderer::Impl& get(const Renderer& renderer);

  static hierro::StatusOr<std::unique_ptr<Renderer>>
  init_headless(const GpuHeadlessDesc& desc);
  static GpuContext& gpu(Renderer& renderer);
  static DescriptorBackend& descriptors(Renderer& renderer);
  static TransferManager& transfer(Renderer& renderer);
  static FrameScheduler& scheduler(Renderer& renderer);
  static RenderGraph& graph(Renderer& renderer);
  static vk::Format color_format(Renderer& renderer);

  static hierro::Status refresh_desc(Renderer& renderer, ImageId id, const Image& image);
  static hierro::StatusOr<uint32_t> get_desc(Renderer& renderer, ImageId id, bool storage);
  static hierro::StatusOr<Pipeline*> create_pipeline(Renderer& renderer, PipelineDesc desc);
  static hierro::StatusOr<ShaderReloadResult>
  reload_modified_pipelines(Renderer& renderer, bool force);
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
