#pragma once

#include <absl/status/status.h>
#include <absl/status/statusor.h>
#include <absl/status/status_macros.h>
#include <absl/status/vk_status_macros.h>
#include <vulkan/vulkan_raii.hpp>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <stb/stb_image.h>
#include <absl/container/flat_hash_map.h>
#include <glm/gtx/hash.hpp>
#include "hierro/resource.hpp"
#include <vk_mem_alloc.h>

namespace hierro {

constexpr int MAX_FRAMES_IN_FLIGHT = 2;

class Renderer {
public:
  absl::Status run();
  absl::Status init();

  bool framebuffer_resized = false;

  vk::raii::Instance instance = nullptr;
  vk::raii::PhysicalDevice physical_device = nullptr;
  vk::raii::Device device = nullptr;

private:
  absl::StatusOr<bool> is_device_suitable(vk::raii::PhysicalDevice& device);
  absl::Status init_vulkan();
  absl::Status init_surface();
  void init_window();
  absl::Status cleanup();
  absl::StatusOr<vk::raii::ShaderModule>
  create_shader_module(const std::vector<char>& code);
  absl::Status transition_image_layout(
    vk::Image image,
    vk::ImageLayout old_layout,
    vk::ImageLayout new_layout,
    uint32_t mip_levels
  );
  void transition_image_layout(
    vk::Image image,
    vk::ImageLayout old_layout,
    vk::ImageLayout new_layout,
    vk::AccessFlags2 src_access_mask,
    vk::AccessFlags2 dst_access_mask,
    vk::PipelineStageFlags2 src_stage_mask,
    vk::PipelineStageFlags2 dst_stage_mask,
    vk::ImageAspectFlags image_aspect_flags
  );
  void record_command_buffer(uint32_t image_index);
  absl::Status draw_frame();

  absl::Status create_vulkan_instance();
  absl::Status pick_physical_device();
  absl::Status create_logical_device();
  absl::Status init_vma();
  absl::Status create_swap_chain();
  absl::Status create_image_views();
  absl::Status create_descriptor_set_layout();
  absl::Status create_graphics_pipeline();
  absl::Status create_command_pool();
  absl::Status create_texture_image();
  absl::Status create_depth_resources();
  absl::Status create_color_resources();
  absl::Status create_texture_image_view();
  absl::Status create_texture_sampler();
  absl::Status load_model();
  absl::Status create_vertex_buffer();
  absl::Status create_index_buffer();
  absl::Status create_uniform_buffers();
  absl::Status create_descriptor_pool();
  absl::Status create_descriptor_sets();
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

  absl::Status update_uniform_buffer(uint32_t current_image);

  absl::Status cleanup_swap_chain();
  absl::Status recreate_swap_chain();

  absl::StatusOr<vk::raii::ImageView> create_image_view(
    vk::Image const& image,
    vk::Format format,
    vk::ImageAspectFlags aspectFlags,
    uint32_t mip_levels
  );

  absl::StatusOr<uint32_t>
  find_memory_type(uint32_t type_filter, vk::MemoryPropertyFlags properties);

  absl::StatusOr<std::unique_ptr<Buffer>> create_buffer(
    vk::DeviceSize size,
    vk::BufferUsageFlags usage,
    vk::MemoryPropertyFlags properties
  );

  absl::StatusOr<std::unique_ptr<Image>> create_image(
    uint32_t width,
    uint32_t height,
    vk::Format format,
    vk::ImageTiling tiling,
    vk::ImageUsageFlags usage,
    vk::MemoryPropertyFlags properties,
    uint32_t mip_levels,
    vk::SampleCountFlagBits num_samples
  );

  absl::Status copy_buffer(
    vk::Buffer src_buffer,
    vk::Buffer dst_buffer,
    vk::DeviceSize size
  );

  absl::Status copy_buffer_to_image(
    vk::raii::CommandBuffer& command_buffer,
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

  GLFWwindow* window;
  vk::raii::Context context;
  vk::raii::Queue queue = nullptr;
  uint32_t queue_index = ~0;
  vk::raii::SurfaceKHR surface = nullptr;
  vk::raii::SwapchainKHR swap_chain = nullptr;
  std::vector<vk::Image> swap_chain_images;
  vk::Extent2D swap_chain_extent;
  vk::SurfaceFormatKHR swap_chain_surface_format;
  std::vector<vk::raii::ImageView> swap_chain_image_views;

  vk::raii::DescriptorSetLayout descriptor_set_layout = nullptr;
  vk::raii::PipelineLayout pipeline_layout = nullptr;
  vk::raii::Pipeline graphics_pipeline = nullptr;

  vk::raii::CommandPool command_pool = nullptr;
  std::vector<vk::raii::CommandBuffer> command_buffers;

  std::vector<vk::raii::Semaphore> present_complete_semaphores;
  std::vector<vk::raii::Semaphore> render_finished_semaphores;
  std::vector<vk::raii::Fence> in_flight_fences;

  std::unique_ptr<Buffer> vertex_buffer;
  std::unique_ptr<Buffer> index_buffer;
  std::vector<std::unique_ptr<Buffer>> uniform_buffers;

  vk::raii::DescriptorPool descriptor_pool = nullptr;
  std::vector<vk::raii::DescriptorSet> descriptor_sets;

  std::unique_ptr<Image> texture_image;
  vk::raii::ImageView texture_image_view = nullptr;
  vk::raii::Sampler texture_sampler = nullptr;

  std::unique_ptr<Image> depth_image;
  vk::raii::ImageView depth_image_view = nullptr;

  std::unique_ptr<Image> color_image;
  vk::raii::ImageView color_image_view = nullptr;

  std::vector<Vertex> vertices;
  std::vector<uint16_t> indices;

  uint32_t mip_levels;

  vk::SampleCountFlagBits msaa_samples = vk::SampleCountFlagBits::e1;

  uint32_t frame_index = 0;

  std::shared_ptr<Allocator> allocator = nullptr;
};
} // namespace hierro
