#pragma once

// Explicit native escape hatch. Ordinary consumers should use hierro.hpp only.
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/acceleration_structure.hpp"
#include "hierro/render/app/geometry.hpp"
#include "hierro/render/rhi/renderer.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/core/base/types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

namespace native::vulkan {

  struct NativeHeadlessDesc {
    Extent2D extent { 1, 1 };
    Format format = Format::eB8G8R8A8Unorm;
    std::vector<std::string> extra_instance_extensions {};
    std::vector<std::string> extra_device_extensions {};
    std::vector<std::string> optional_device_extensions {};
    std::function<bool(vk::PhysicalDevice)> physical_device_selector {};
  };

  struct ExternalRenderTargetDesc {
    vk::Image image {};
    vk::ImageView image_view {};
    vk::Format format = vk::Format::eB8G8R8A8Unorm;
    Extent2D extent {};
    std::optional<vk::Rect2D> render_area {};
    vk::ImageLayout initial_layout = vk::ImageLayout::eUndefined;
    vk::ImageLayout final_layout = vk::ImageLayout::eGeneral;
    uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
    // Optional target-local hook; ExternalSyncDesc::pre_render takes
    // precedence when both are set.
    std::function<hierro::Status(vk::CommandBuffer)> pre_render {};
  };

  struct ExternalSyncDesc {
    std::span<const vk::SemaphoreSubmitInfo> wait_semaphores {};
    std::span<const vk::SemaphoreSubmitInfo> signal_semaphores {};
    bool wait_idle = false;
    // Records into the frame's command buffer after it begins and before the
    // render graph executes. Returning an error aborts the frame cleanly.
    std::function<hierro::Status(vk::CommandBuffer)> pre_render {};
    // External textures sampled during this frame; hierro automatically emits
    // batched ImageMemoryBarrier2 transitions to eShaderReadOnlyOptimal for any
    // texture whose tracked layout differs, then updates its tracked layout.
    std::span<const TextureHandle> external_read_textures {};
    // Optional source queue family for acquiring ownership of
    // external_read_textures during the pre-render barrier. Ignored when set
    // to VK_QUEUE_FAMILY_IGNORED or equal to hierro's queue family.
    uint32_t external_read_src_queue_family = VK_QUEUE_FAMILY_IGNORED;
    // Recorded after the render graph finishes (and target reaches final_layout),
    // before the command buffer ends and submits.
    std::function<hierro::Status(vk::CommandBuffer)> post_render {};
    // Optional out-parameter receiving the monotonic timeline submit serial on
    // success (pass directly to Renderer::defer_release / wait_serial).
    uint64_t* out_submit_serial = nullptr;
  };

  hierro::StatusOr<std::unique_ptr<Renderer>> init_headless(const NativeHeadlessDesc& desc);
  hierro::Status render_frame_to_external(
    Renderer& renderer,
    const ExternalRenderTargetDesc& target,
    const ExternalSyncDesc& sync = {}
  );

  // Records and synchronously submits a one-shot command buffer. The callback
  // runs while the command buffer is recording; returning an error aborts the
  // submission without poisoning the renderer.
  hierro::Status immediate_submit(
    Renderer& renderer,
    const std::function<hierro::Status(vk::CommandBuffer)>& record
  );

  struct ExternalImageReadbackDesc {
    vk::Image image {};
    vk::Format format = vk::Format::eB8G8R8A8Unorm;
    Rect2D region {};
    vk::ImageLayout current_layout = vk::ImageLayout::eGeneral;
    vk::ImageLayout final_layout = vk::ImageLayout::eGeneral;
    uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
  };

  std::optional<uint32_t>
  find_memory_type(Renderer& renderer, uint32_t type_bits, vk::MemoryPropertyFlags required);
  // Copies a region from an externally owned image into caller memory using a
  // one-shot immediate submission and a host-visible staging buffer.
  hierro::Status readback_external_image(
    Renderer& renderer,
    const ExternalImageReadbackDesc& desc,
    std::span<uint8_t> dst,
    uint32_t dst_stride = 0
  );

  vk::Instance instance(Renderer& renderer);
  vk::Device device(Renderer& renderer);
  vk::Queue queue(Renderer& renderer);
  vk::PhysicalDevice physical_device(Renderer& renderer);
  bool has_device_extension(Renderer& renderer, std::string_view extension_name);
  uint32_t queue_family_index(Renderer& renderer);
  bool ray_query_enabled(Renderer& renderer);
  vk::AccelerationStructureKHR
  acceleration_structure_handle(const AccelerationStructure& acceleration_structure);

  struct ExternalImageViewDesc {
    vk::Image image {};
    vk::ImageView image_view {};
    vk::Format format = vk::Format::eB8G8R8A8Unorm;
    Extent2D extent {};
    Sampler sampler = Sampler::eLinearClamp;
    // Layout the host currently keeps the image in (default preserves
    // existing callers that already leave it shader-read).
    vk::ImageLayout current_layout = vk::ImageLayout::eShaderReadOnlyOptimal;
  };

  // Registers an externally owned, already SHADER_READ_ONLY_OPTIMAL view as a
  // bindless texture. Neither vk::Image nor vk::ImageView is destroyed by hierro.
  hierro::StatusOr<TextureHandle> import_external_image(
    Renderer& renderer,
    ResourceManager& resources,
    std::string_view name,
    const ExternalImageViewDesc& desc
  );
  hierro::Status update_external_image(
    Renderer& renderer,
    ResourceManager& resources,
    TextureHandle handle,
    const ExternalImageViewDesc& desc
  );
  // Releases only the bindless descriptor slot. The host still owns the image
  // and view and must keep them alive until this call returns.
  hierro::Status unregister_external_image(ResourceManager& resources, TextureHandle handle);
  // Re-marks the current layout of an imported external image (for example
  // after the host transitions it outside of external_read_textures).
  hierro::Status set_external_image_layout(
    ResourceManager& resources,
    TextureHandle handle,
    vk::ImageLayout layout
  );
  // Destroys temporary Vulkan semaphores once `serial` completes on the GPU.
  void defer_destroy_semaphores(
    Renderer& renderer,
    uint64_t serial,
    std::vector<vk::Semaphore> semaphores
  );

  vk::CommandBuffer command_buffer(RenderContext& context);
  hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id);
  vk::Buffer buffer(const Buffer& bufferHandle);
  hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(Renderer& renderer, const std::vector<char>& code);

} // namespace native::vulkan

} // namespace hierro
