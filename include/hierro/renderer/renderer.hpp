#pragma once

#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/canvas/canvas.hpp"
#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/instance.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/snapshot.hpp"
#include "hierro/renderer/swapchain.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/types.hpp"
#include <vulkan/vulkan_raii.hpp>
#include <filesystem>
#include <span>
#include <string_view>
#include <unordered_map>
#include <string>
#include <vector>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 3;

class ResourceManager;
class Texture;

// One texture's texels for Renderer::upload_textures().
struct TextureUpload {
  Texture* texture = nullptr;
  const void* data = nullptr;
};

class Renderer {
public:
  static hierro::StatusOr<std::unique_ptr<Renderer>> init(Canvas& canvas);

  // Borrowed; valid for the renderer lifetime.
  RenderGraph& graph();
  // Owns long-lived textures/meshes; the graph borrows from it.
  ResourceManager& resources();

  bool is_headless() const {
    return !this->has_surface();
  }

  bool has_surface() const;
  // Swapchain extent when windowed, canvas size when headless.
  hierro::Extent2D get_extent() const;
  vk::Format get_color_format() const;

  // Replaces the whole contents of Texture::create()/load() textures. All
  // uploads share one staging buffer and one submit, which matters when a
  // frame re-uploads several maps (the alternative, one copy+wait each, costs
  // a queue drain per texture). Textures must keep their size and format.
  hierro::Status upload_textures(std::span<const TextureUpload> uploads);

  hierro::Status recreate_swapchain();

  ~Renderer();

  // Borrowed, cached, valid for renderer lifetime. Prefer pass.attach_pipeline().
  hierro::StatusOr<Pipeline*> create_pipeline(PipelineDesc desc);

  hierro::StatusOr<Geometry> create_geometry(MeshData parsed);

  // Windowed presents; headless renders and waits (readback right after is safe).
  hierro::Status render_frame();
  // 4-channel pixels per image, top-left origin, one plane per id. T selects
  // the decode: uint8_t reads 8-bit RGBA/BGRA targets (see Snapshot), float
  // reads RGBA32F/RGBA16F. readback_all() shares one staging copy and one
  // submit across all ids. Call after render_frame(); only uint8_t and float
  // are instantiated.
  template<typename T>
  hierro::StatusOr<std::vector<T>> readback(ImageId id);
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_all(std::span<const ImageId> ids);
  // readback() + extent. Does NOT render.
  hierro::StatusOr<Snapshot> snapshot(ImageId id);

  // Bindless descriptors for a graph image. `sampled` returns the image plus
  // a sampler: imported textures carry their own, graph targets use
  // linear-clamp. `storage` occupies a separate heap slot.
  hierro::StatusOr<SampledImage> sampled(ImageId id);
  hierro::StatusOr<uint32_t> storage(ImageId id);

  // 4 MiB per in-flight frame; errors on overflow/unmapped memory.
  hierro::StatusOr<GpuAddress> alloc_transient(const void* data, size_t size, size_t align = 16);
  // Cached bindless sampler descriptor for a preset.
  hierro::StatusOr<uint32_t> get_sampler(Sampler sampler);

  // Borrowed target (see init): must outlive the renderer.
  Canvas* canvas = nullptr;
  // Raw handles read directly by Buffer/Image/Swapchain/Allocator.
  std::unique_ptr<Instance> instance = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device = nullptr;
  std::shared_ptr<Allocator> allocator;

private:
  friend class Texture;
  friend class Pipeline;
  friend class Pass;
  friend class RenderGraph;

  hierro::StatusOr<uint32_t> get_desc(ImageId id, bool storage);
  // Drops cached descriptor indices; call after (re)allocating the image.
  void invalidate_desc(ImageId id);

  // Bindless descriptor indices, keyed by graph image. Invalidated when an
  // image is reallocated so stale views are never sampled.
  struct DescriptorCache {
    std::unordered_map<ImageId, uint32_t> sampled;
    std::unordered_map<ImageId, uint32_t> storage;
  };

  DescriptorCache descriptors_;

  vk::raii::CommandPool command_pool = nullptr;
  // Dedicated single-time pool, reset after each wait. Never allocate frame buffers here.
  vk::raii::CommandPool single_time_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;
  std::vector<VkFence> images_in_flight;

  uint32_t frame_index = 0;

  std::unique_ptr<Swapchain> swapchain;
  std::unique_ptr<RenderGraph> render_graph;
  std::unique_ptr<ResourceManager> resource_manager;
  std::unique_ptr<DescriptorHeap> descriptor_heap;

  // Keyed by shader + formats; compute and graphics never share an entry.
  std::unordered_map<std::string, std::unique_ptr<Pipeline>> pipelines;

  std::vector<std::unique_ptr<Buffer>> transient_buffers;
  std::vector<size_t> transient_offsets;
  std::unordered_map<Sampler::Preset, uint32_t> samplers_;

  hierro::StatusOr<Pipeline*> create_pipeline(Pass& pass, const std::filesystem::path& shader);

  hierro::StatusOr<vk::Extent2D> image_extent(ImageId id);

  // Reusable host-visible staging buffer for the transfer paths, grown on
  // demand (power of two, >= 1 MB). Allocating a fresh one per call measured
  // 15-19 ms for a ~60 MB frame upload - several times the copy it exists for -
  // so one buffer per host-access mode is kept instead; the two modes keep
  // their optimal memory type (write-combined for uploads, host-cached for
  // readbacks) and their own transfer usage. Valid until the next call.
  hierro::StatusOr<Buffer*>
  staging_buffer(vk::DeviceSize size, vk::BufferUsageFlags usage, Buffer::HostAccess access);
  std::unique_ptr<Buffer> upload_staging_;
  vk::DeviceSize upload_staging_size_ = 0;
  std::unique_ptr<Buffer> readback_staging_;
  vk::DeviceSize readback_staging_size_ = 0;
  // Shared body of readback(): one staging copy + one submit for all ids.
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_impl(std::span<const ImageId> ids);

  hierro::Status init();
  // Frame prologue shared by present_frame()/render_once().
  hierro::Status begin_frame(std::string_view what);
  hierro::Status present_frame();
  hierro::Status render_once();
  hierro::Status create_command_pool();
  hierro::Status create_command_buffers();
  hierro::Status create_sync_objects();

  hierro::StatusOr<vk::raii::ShaderModule> create_shader_module(const std::vector<char>& code);
  hierro::StatusOr<std::unique_ptr<Buffer>> create_vertex_buffer(std::vector<Vertex> vertices);
  hierro::StatusOr<std::unique_ptr<Buffer>> create_index_buffer(std::vector<uint32_t> indices);
  // Shared body: stage through host-visible memory, copy to device-local.
  hierro::StatusOr<std::unique_ptr<Buffer>>
  create_device_buffer(const void* data, vk::DeviceSize size, vk::BufferUsageFlags usage);

  hierro::Status generate_mipmaps(
    vk::Image image,
    vk::Format image_format,
    int32_t tex_width,
    int32_t tex_height,
    uint32_t mip_levels
  );
  hierro::StatusOr<vk::raii::CommandBuffer> begin_single_time_commands();
  // Submits, waits, then resets the single-time pool.
  hierro::Status end_single_time_commands(vk::raii::CommandBuffer&& command_buffer);
  hierro::Status copy_buffer(vk::Buffer src_buffer, vk::Buffer dst_buffer, vk::DeviceSize size);
  hierro::Status
  copy_buffer_to_image(vk::Buffer buffer, vk::Image image, uint32_t width, uint32_t height);
};
} // namespace hierro
