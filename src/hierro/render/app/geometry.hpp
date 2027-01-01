#pragma once

#include "hierro/core/base/types.hpp"
#include <cstdint>
#include <memory>

namespace hierro {

// GPU-resident vertex/index buffers for one mesh, plus its device addresses.
struct Geometry {
  ~Geometry();
  Geometry(const Geometry&) = delete;
  Geometry& operator=(const Geometry&) = delete;
  Geometry(Geometry&&) noexcept;
  Geometry& operator=(Geometry&&) noexcept;

  MeshAddress address() const;
  uint32_t index_count() const;

  struct Impl;

private:
  friend struct GeometryInternal;
  Geometry();
  explicit Geometry(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hierro
