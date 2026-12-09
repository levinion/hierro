#pragma once

// Explicit native escape hatch. Ordinary consumers should use hierro.hpp only.
#include "hierro/render/buffer.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/render/geometry.hpp"
#include "hierro/render/renderer.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/core/types.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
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
    vk::ImageLayout initial_layout = vk::ImageLayout::eUndefined;
    vk::ImageLayout final_layout = vk::ImageLayout::eGeneral;
    uint32_t foreign_queue_family = VK_QUEUE_FAMILY_IGNORED;
  };

  struct ExternalSyncDesc {
    std::span<const vk::SemaphoreSubmitInfo> wait_semaphores {};
    std::span<const vk::SemaphoreSubmitInfo> signal_semaphores {};
    bool wait_idle = false;
  };

  hierro::StatusOr<std::unique_ptr<Renderer>> init_headless(const NativeHeadlessDesc& desc);
  hierro::Status render_frame_to_external(
    Renderer& renderer,
    const ExternalRenderTargetDesc& target,
    const ExternalSyncDesc& sync = {}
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

  vk::CommandBuffer command_buffer(RenderContext& context);
  hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id);
  vk::Buffer buffer(const Buffer& bufferHandle);
  hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(Renderer& renderer, const std::vector<char>& code);

} // namespace native::vulkan

} // namespace hierro
