#pragma once

// Explicit native escape hatch. Ordinary consumers should use hierro.hpp only.
#include "hierro/render/buffer.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/render/geometry.hpp"
#include "hierro/render/renderer.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/core/types.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

namespace native::vulkan {

  vk::Device device(Renderer& renderer);
  vk::PhysicalDevice physical_device(Renderer& renderer);
  uint32_t queue_family_index(Renderer& renderer);
  bool ray_query_enabled(Renderer& renderer);
  vk::AccelerationStructureKHR
  acceleration_structure_handle(const AccelerationStructure& acceleration_structure);

  vk::CommandBuffer command_buffer(RenderContext& context);
  hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id);
  vk::Buffer buffer(const Buffer& bufferHandle);
  hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(Renderer& renderer, const std::vector<char>& code);

} // namespace native::vulkan

} // namespace hierro
