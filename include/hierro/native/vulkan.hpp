#pragma once

// Explicit native escape hatch. Ordinary consumers should use hierro.hpp only.
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/context.hpp"
#include "hierro/renderer/geometry.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/resource_id.hpp"
#include "hierro/types.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.hpp>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

// std430-compatible ray batch records shared with Slang ray-query kernels.
struct RayQueryRay {
  std::array<float, 3> origin {};
  float t_min = 0.001f;
  std::array<float, 3> direction { 0.f, 0.f, -1.f };
  float t_max = 1.0e30f;
};

struct RayQueryHit {
  float distance = 0.f;
  uint32_t instance_id = UINT32_MAX;
  uint32_t primitive_index = UINT32_MAX;
  uint32_t hit = 0;
};

static_assert(sizeof(RayQueryRay) == 32);
static_assert(sizeof(RayQueryHit) == 16);

struct RayTracingInstance {
  const class AccelerationStructure* bottom_level = nullptr;
  vk::TransformMatrixKHR transform = vk::TransformMatrixKHR(
    { std::array<float, 4> { 1.f, 0.f, 0.f, 0.f },
      std::array<float, 4> { 0.f, 1.f, 0.f, 0.f },
      std::array<float, 4> { 0.f, 0.f, 1.f, 0.f } }
  );
  uint32_t custom_index = 0;
  uint8_t mask = 0xff;
  vk::GeometryInstanceFlagsKHR flags = vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable;
};

class AccelerationStructure {
public:
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_bottom_level(Renderer& renderer, const Geometry& geometry);
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_top_level(Renderer& renderer, std::span<const RayTracingInstance> instances);

  ~AccelerationStructure();
  AccelerationStructure(const AccelerationStructure&) = delete;
  AccelerationStructure& operator=(const AccelerationStructure&) = delete;
  AccelerationStructure(AccelerationStructure&&) noexcept;
  AccelerationStructure& operator=(AccelerationStructure&&) noexcept;

  vk::AccelerationStructureKHR handle() const;
  GpuAddress address() const;
  bool is_top_level() const;

  struct Impl;

private:
  friend struct AccelerationStructureInternal;
  AccelerationStructure();
  explicit AccelerationStructure(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

namespace native::vulkan {

  vk::Device device(Renderer& renderer);
  vk::PhysicalDevice physical_device(Renderer& renderer);
  uint32_t queue_family_index(Renderer& renderer);
  bool ray_query_enabled(Renderer& renderer);

  vk::CommandBuffer command_buffer(RenderContext& context);
  hierro::StatusOr<vk::ImageView> image_view(RenderContext& context, ImageId id);
  vk::Buffer buffer(const Buffer& bufferHandle);
  hierro::StatusOr<vk::raii::ShaderModule>
  create_shader_module(Renderer& renderer, const std::vector<char>& code);

} // namespace native::vulkan

} // namespace hierro
