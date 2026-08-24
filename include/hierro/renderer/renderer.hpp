#pragma once

#include "hierro/app/window.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/descriptor_heap.hpp"
#include "hierro/renderer/device.hpp"
#include "hierro/renderer/instance.hpp"
#include "hierro/renderer/render_graph.hpp"
#include "hierro/renderer/swapchain.hpp"
#include "hierro/renderer/texture.hpp"
#include "hierro/renderer/vertex.hpp"
#include <vulkan/vulkan_raii.hpp>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb/stb_image.h>
#include <absl/container/flat_hash_map.h>
#include <glm/gtx/hash.hpp>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 1;

class Application;

class Renderer {
public:
  static absl::StatusOr<std::unique_ptr<Renderer>> init(Window* window);

  bool framebuffer_resized = false;

  std::unique_ptr<Instance> instance = nullptr;
  vk::raii::SurfaceKHR surface = nullptr;
  std::unique_ptr<Device> device = nullptr;

  ~Renderer();
  absl::StatusOr<vk::raii::ShaderModule>
  create_shader_module(const std::vector<char>& code);

  absl::Status draw_frame();

  absl::Status create_command_pool();

  absl::StatusOr<std::unique_ptr<Buffer>>
  create_vertex_buffer(std::vector<Vertex> vertices);

  absl::StatusOr<std::unique_ptr<Buffer>>
  create_index_buffer(std::vector<uint16_t> indices);

  absl::StatusOr<std::unique_ptr<Buffer>> create_uniform_buffer(uint size);

  absl::Status create_command_buffers();

  absl::Status create_sync_objects();

  absl::Status generate_mipmaps(
    vk::Image image,
    vk::Format image_format,
    int32_t tex_width,
    int32_t tex_height,
    uint32_t mip_levels
  );

  absl::StatusOr<vk::raii::CommandBuffer> begin_single_time_commands();
  void end_single_time_commands(vk::raii::CommandBuffer&& command_buffer);

  absl::Status recreate_swap_chain();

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

  vk::SampleCountFlagBits get_max_usable_sample_count();

  std::vector<const char*> required_device_extension = {
    vk::KHRSwapchainExtensionName,
    vk::KHRSynchronization2ExtensionName
  };

  Window* window = nullptr;
  std::shared_ptr<Allocator> allocator;

  vk::raii::CommandPool command_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;

  vk::SampleCountFlagBits msaa_samples = vk::SampleCountFlagBits::e1;
  uint32_t frame_index = 0;

  std::unique_ptr<Swapchain> swapchain;
  std::unique_ptr<RenderGraph> render_graph;
  std::unique_ptr<DescriptorHeap> descriptor_heap;

private:
  absl::Status init();
};
} // namespace hierro
