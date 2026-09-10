#pragma once

#include "hierro/renderer/buffer.hpp"
#include "hierro/types.hpp"
#include <cstdint>
#include <memory>

namespace hierro {

// GPU-resident vertex/index buffers for one mesh, plus its device addresses.
struct Geometry {
  std::unique_ptr<Buffer> vertex_buffer;
  std::unique_ptr<Buffer> index_buffer;
  uint32_t index_count = 0;

  MeshAddress address() const {
    MeshAddress a {};
    if (this->vertex_buffer) {
      a.verts = this->vertex_buffer->get_address();
    }
    if (this->index_buffer) {
      a.indices = this->index_buffer->get_address();
    }
    a.index_count = this->index_count;
    return a;
  }
};

} // namespace hierro
