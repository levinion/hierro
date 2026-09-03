#pragma once

#include "hierro/app/window.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/instance.hpp"
#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/swapchain.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/types.hpp"
#include <vulkan/vulkan_raii.hpp>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb/stb_image.h>
#include <absl/container/flat_hash_map.h>
#include <glm/gtx/hash.hpp>
#include <map>
#include <tuple>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 3;

class Application;

struct Geometry {
  std::unique_ptr<Buffer> vertex_buffer;
  std::unique_ptr<Buffer> index_buffer;
  uint32_t vertex_count = 0;
  uint32_t index_count = 0;

  MeshAddress address() const {
    MeshAddress a {};
    if (this->vertex_buffer) {
      a.verts = this->vertex_buffer->get_address();
    }
    if (this->index_buffer) {
      a.indices = this->index_buffer->get_address();
    }
    a.index_count = this->index_count;
    a.vertex_count = this->vertex_count;
    return a;
  }
};

class Renderer {
public:
  static absl::StatusOr<std::unique_ptr<Renderer>> init(Window* window);

  bool framebuffer_resized = false;

  std::unique_ptr<Instance> instance = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device = nullptr;

  ~Renderer();

  // pipelines are owned by the renderer (like passes by the graph);
  // returned pointer stays valid for renderer lifetime.
  // Prefer pass.attach_pipeline() for pass-derived pipelines (cached).
  absl::StatusOr<Pipeline*> create_pipeline(PipelineDesc desc);

  absl::StatusOr<Geometry> create_geometry(
    std::pair<std::vector<Vertex>, std::vector<uint32_t>> parsed
  );

  absl::Status draw_frame();
  absl::Status recreate_swap_chain();

  Window* window = nullptr;
  std::shared_ptr<Allocator> allocator;

  vk::raii::CommandPool command_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;
  // which in-flight fence currently owns each swapchain image (for reuse safety)
  std::vector<VkFence> images_in_flight;

  Samples msaa_samples = Samples::e1;
  uint32_t frame_index = 0;

  std::unique_ptr<Swapchain> swapchain;
  std::unique_ptr<RenderGraph> render_graph;
  std::unique_ptr<DescriptorHeap> descriptor_heap;
  // owned + deduped: identical (shader, formats, samples) share one entry
  struct PipelineKey {
    std::string shader;
    std::vector<Format> colors;
    Format depth = Format::eUndefined;
    Samples samples = Samples::e1;
    bool operator<(PipelineKey const& o) const {
      return std::tie(shader, colors, depth, samples)
        < std::tie(o.shader, o.colors, o.depth, o.samples);
    }
  };
  std::map<PipelineKey, std::unique_ptr<Pipeline>> pipelines;

  // transient upload arenas: one per in-flight frame, reset when its fence is waited
  std::vector<std::unique_ptr<Buffer>> transient_buffers;
  std::vector<size_t> transient_offsets;
  uint64_t frame_counter = 0;
  std::unordered_map<ImageId, uint32_t>
    image_desc_cache; // ImageId -> descriptor handle

  // returns 0 on failure (null arena / overflow); callers must handle
  GpuAddress alloc_transient(const void* data, size_t size, size_t align = 16);
  uint32_t sampler_linear_clamp = UINT32_MAX; // lazy global sampler
  uint32_t get_sampler_linear_clamp();

private:
  friend class Texture;
  friend class Pipeline;
  friend class Pass;

  // derive color/depth/samples from a built pass and attach it;
  // execute auto-binds pass->pipeline before on_execute
  absl::StatusOr<Pipeline*> create_pipeline(
    Pass& pass,
    const std::string& shader
  );

  absl::Status init();
  absl::Status create_command_pool();
  absl::Status create_command_buffers();
  absl::Status create_sync_objects();

  absl::StatusOr<vk::raii::ShaderModule>
  create_shader_module(const std::vector<char>& code);
  absl::StatusOr<std::unique_ptr<Buffer>>
  create_vertex_buffer(std::vector<Vertex> vertices);
  absl::StatusOr<std::unique_ptr<Buffer>>
  create_index_buffer(std::vector<uint32_t> indices);

  absl::Status generate_mipmaps(
    vk::Image image,
    vk::Format image_format,
    int32_t tex_width,
    int32_t tex_height,
    uint32_t mip_levels
  );
  absl::StatusOr<vk::raii::CommandBuffer> begin_single_time_commands();
  void end_single_time_commands(vk::raii::CommandBuffer&& command_buffer);
  absl::Status copy_buffer(
    vk::Buffer src_buffer,
    vk::Buffer dst_buffer,
    vk::DeviceSize size
  );
  absl::Status copy_buffer_to_image(
    vk::Buffer buffer,
    vk::Image image,
    uint32_t width,
    uint32_t height
  );
};
} // namespace hierro
