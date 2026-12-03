#pragma once

#include "hierro/renderer/acceleration_structure.hpp"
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
class AccelerationStructure;

struct TextureUpload {
  Texture* texture = nullptr;
  const void* data = nullptr;
};

class Renderer {
public:
  static hierro::StatusOr<std::unique_ptr<Renderer>> init(Canvas& canvas);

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

  // Batch replacement of existing textures (same shape and format) in one submit.
  hierro::Status upload_textures(std::span<const TextureUpload> uploads);

  hierro::Status recreate_swapchain();

  ~Renderer();

  // Borrowed, cached, valid for renderer lifetime. Prefer pass.attach_pipeline().
  hierro::StatusOr<Pipeline*> create_pipeline(PipelineDesc desc);

  hierro::StatusOr<Geometry> create_geometry(MeshData parsed);

  // Windowed presents; headless renders and waits (readback right after is safe).
  hierro::Status render_frame();
  // After render_frame(): top-left-origin RGBA/BGRA8 as uint8_t, or
  // RGBA16F/32F as float. readback_all() copies all ids in one submit.
  template<typename T>
  hierro::StatusOr<std::vector<T>> readback(ImageId id);
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_all(std::span<const ImageId> ids);
  // readback() + extent. Does NOT render.
  hierro::StatusOr<Snapshot> snapshot(ImageId id);

  // Imported images keep their sampler; graph targets use linear-clamp.
  // Storage images occupy separate descriptor slots.
  hierro::StatusOr<SampledImage> sampled(ImageId id);
  hierro::StatusOr<uint32_t> storage(ImageId id);

  // 4 MiB per in-flight frame; errors on overflow/unmapped memory.
  hierro::StatusOr<GpuAddress> alloc_transient(const void* data, size_t size, size_t align = 16);
  hierro::StatusOr<uint32_t> get_sampler(Sampler sampler);

  // Heap mode: vkCmdPushDataEXT. Bindless mode: vkCmdPushConstants through
  // the shared set-0 pipeline layout. Maximum size is the 128-byte Vulkan
  // guaranteed push-constant limit.
  void push_data(vk::raii::CommandBuffer& cmd, const void* data, size_t size);

  // Borrowed target (see init): must outlive the renderer.
  Canvas* canvas = nullptr;
  // Raw handles read directly by Buffer/Image/Swapchain/Allocator.
  std::unique_ptr<Instance> instance = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device = nullptr;
  std::shared_ptr<Allocator> allocator;

private:
  friend class Texture;
  friend class AccelerationStructure;
  friend class Pipeline;
  friend class Pass;
  friend class RenderGraph;
  friend class RenderContext;

  hierro::StatusOr<uint32_t> get_desc(ImageId id, bool storage);
  hierro::Status refresh_desc(ImageId id, const Image& image);

  // Descriptor indices stay stable across target reallocations.
  struct DescriptorCache {
    std::unordered_map<ImageId, uint32_t> sampled;
    std::unordered_map<ImageId, uint32_t> storage;
  };

  DescriptorCache descriptors_;

  vk::raii::CommandPool command_pool = nullptr;
  // Kept separate from frame buffers; reset after each wait.
  vk::raii::CommandPool single_time_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  // Acquire semaphores follow frame slots; present-wait semaphores follow swapchain images.
  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;
  std::vector<VkFence> images_in_flight;

  uint32_t frame_index = 0;
  bool unusable_ = false;
  std::string unusable_reason_;

  std::unique_ptr<Swapchain> swapchain;
  std::unique_ptr<RenderGraph> render_graph;
  std::unique_ptr<ResourceManager> resource_manager;
  std::unique_ptr<DescriptorHeap> descriptor_heap;

  // Keyed by shader + formats; compute and graphics never share an entry.
  std::unordered_map<std::string, std::unique_ptr<Pipeline>> pipelines;

  std::vector<std::unique_ptr<Buffer>> transient_buffers;
  std::vector<size_t> transient_offsets;

  hierro::StatusOr<Pipeline*> create_pipeline(Pass& pass, const std::filesystem::path& shader);

  hierro::StatusOr<vk::Extent2D> image_extent(ImageId id);

  enum class StagingPurpose { eUpload, eReadback };
  struct StagingBuffer {
    // Large uploads are owned by the caller until its synchronous submit finishes.
    std::unique_ptr<Buffer> temporary;
    Buffer* buffer = nullptr;
  };
  // Uploads cache at most 16 MiB; larger requests use an exact-size temporary.
  // Readback keeps its separate host-cached buffer.
  hierro::StatusOr<StagingBuffer> staging_buffer(vk::DeviceSize size, StagingPurpose purpose);
  std::unique_ptr<Buffer> upload_staging_;
  std::unique_ptr<Buffer> readback_staging_;
  template<typename T>
  hierro::StatusOr<std::vector<std::vector<T>>> readback_impl(std::span<const ImageId> ids);

  hierro::Status init();
  void mark_unusable(std::string_view reason);
  hierro::Status begin_frame(std::string_view what);
  hierro::Status present_frame();
  hierro::Status render_once();
  hierro::Status create_command_pool();
  hierro::Status create_command_buffers();
  hierro::Status create_sync_objects();

  hierro::StatusOr<vk::raii::ShaderModule> create_shader_module(const std::vector<char>& code);
  hierro::StatusOr<vk::raii::CommandBuffer> begin_single_time_commands();
  // Submits, waits, then resets the single-time pool.
  hierro::Status end_single_time_commands(vk::raii::CommandBuffer&& command_buffer);
  hierro::Status upload_buffer_to_image(
    vk::Buffer buffer,
    vk::Image image,
    uint32_t width,
    uint32_t height,
    uint32_t mip_levels,
    vk::Format image_format
  );
};
} // namespace hierro
