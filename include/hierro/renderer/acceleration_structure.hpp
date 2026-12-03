#pragma once

#include "hierro/renderer/geometry.hpp"
#include "hierro/status.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

class GpuContext;
class Renderer;
class AccelerationStructure;

// std430-compatible ray batch records shared with Slang ray-query kernels.
// Normalize direction when RayQueryHit::distance should be in world units.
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

// One instance of a built bottom-level acceleration structure in a TLAS.
// The caller must keep bottom_level alive while this instance is used by a TLAS.
struct RayTracingInstance {
  const AccelerationStructure* bottom_level = nullptr;
  vk::TransformMatrixKHR transform = vk::TransformMatrixKHR(
    { std::array<float, 4> { 1.f, 0.f, 0.f, 0.f },
      std::array<float, 4> { 0.f, 1.f, 0.f, 0.f },
      std::array<float, 4> { 0.f, 0.f, 1.f, 0.f } }
  );
  uint32_t custom_index = 0;
  uint8_t mask = 0xff;
  vk::GeometryInstanceFlagsKHR flags = vk::GeometryInstanceFlagBitsKHR::eTriangleFacingCullDisable;
};

// Static triangle BLAS/TLAS resources for inline ray queries. Bind the returned
// TLAS handle through a VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR descriptor.
// Builds are synchronous, so source Geometry can be released after its BLAS is built.
// A TLAS stores BLAS device addresses, not ownership: every referenced BLAS must
// remain alive until all GPU work using that TLAS has completed.
class AccelerationStructure {
public:
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_bottom_level(GpuContext& gpu, const Geometry& geometry);
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_top_level(GpuContext& gpu, std::span<const RayTracingInstance> instances);
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_bottom_level(Renderer& renderer, const Geometry& geometry);
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>>
  build_top_level(Renderer& renderer, std::span<const RayTracingInstance> instances);

  vk::AccelerationStructureKHR handle() const {
    return *this->structure_;
  }

  GpuAddress address() const {
    return this->address_;
  }

  bool is_top_level() const {
    return this->type_ == vk::AccelerationStructureTypeKHR::eTopLevel;
  }

private:
  static hierro::StatusOr<std::unique_ptr<AccelerationStructure>> build(
    GpuContext& gpu,
    vk::AccelerationStructureTypeKHR type,
    const vk::AccelerationStructureGeometryKHR& geometry,
    uint32_t primitive_count
  );

  GpuContext* gpu_ = nullptr;
  vk::AccelerationStructureTypeKHR type_ = vk::AccelerationStructureTypeKHR::eBottomLevel;
  std::unique_ptr<Buffer> storage_;
  vk::raii::AccelerationStructureKHR structure_ = nullptr;
  GpuAddress address_ = 0;
};

} // namespace hierro
