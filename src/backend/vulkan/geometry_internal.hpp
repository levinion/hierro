#pragma once

#include "backend/vulkan/buffer_internal.hpp"
#include "hierro/renderer/geometry.hpp"
#include <memory>

namespace hierro {

struct Geometry::Impl {
  std::unique_ptr<BufferInternal> vertex_buffer;
  std::unique_ptr<BufferInternal> index_buffer;
  uint32_t index_count = 0;
};

struct GeometryInternal {
  static Geometry create(std::unique_ptr<Geometry::Impl> impl);
  static Geometry::Impl& get(Geometry& geometry);
  static const Geometry::Impl& get(const Geometry& geometry);
};

} // namespace hierro
