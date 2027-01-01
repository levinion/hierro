#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace hierro {

class Renderer;
struct Geometry;
class AccelerationStructure;

// Engine-facing TLAS instance. The Vulkan transform encoding stays private in
// the render implementation; callers only provide a world transform.
struct RayTracingInstance {
  glm::mat4 transform { 1.f };
  const AccelerationStructure* bottom_level = nullptr;
  uint32_t custom_index = 0;
  uint8_t mask = 0xff;
};

// Hardware acceleration structure. Construction is intentionally tied to the
// renderer's GPU context; all Vulkan access is confined to the render module.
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

  GpuAddress address() const;
  bool is_top_level() const;

  struct Impl;

private:
  friend struct AccelerationStructureInternal;
  friend struct native_acceleration_structure_access;
  AccelerationStructure();
  explicit AccelerationStructure(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
