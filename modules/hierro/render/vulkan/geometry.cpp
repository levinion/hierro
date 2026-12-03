#include "hierro/render/vulkan/vulkan_internal.hpp"

namespace hierro {

Geometry::Geometry() = default;

Geometry::~Geometry() = default;

Geometry::Geometry(Geometry&&) noexcept = default;

Geometry& Geometry::operator=(Geometry&&) noexcept = default;

Geometry::Geometry(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

MeshAddress Geometry::address() const {
  MeshAddress address {};
  if (!this->impl_) {
    return address;
  }
  if (this->impl_->vertex_buffer) {
    address.verts = this->impl_->vertex_buffer->get_address();
  }
  if (this->impl_->index_buffer) {
    address.indices = this->impl_->index_buffer->get_address();
  }
  address.index_count = this->impl_->index_count;
  return address;
}

uint32_t Geometry::index_count() const {
  return this->impl_ ? this->impl_->index_count : 0;
}

Geometry GeometryInternal::create(std::unique_ptr<Geometry::Impl> impl) {
  return Geometry(std::move(impl));
}

Geometry::Impl& GeometryInternal::get(Geometry& geometry) {
  return *geometry.impl_;
}

const Geometry::Impl& GeometryInternal::get(const Geometry& geometry) {
  return *geometry.impl_;
}

} // namespace hierro
