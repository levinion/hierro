#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vertex.hpp"

namespace hierro {
namespace {
  Vertex make_vertex(const glm::vec3& position, const glm::vec2& uv, const glm::vec3& normal) {
    return Vertex { position, glm::vec3(1.f), uv, normal };
  }

  void append_face(
    MeshData& mesh,
    const glm::vec3& a,
    const glm::vec3& b,
    const glm::vec3& c,
    const glm::vec3& d
  ) {
    const uint32_t first = static_cast<uint32_t>(mesh.vertices.size());
    const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
    mesh.vertices.push_back(make_vertex(a, { 0.f, 0.f }, normal));
    mesh.vertices.push_back(make_vertex(b, { 1.f, 0.f }, normal));
    mesh.vertices.push_back(make_vertex(c, { 1.f, 1.f }, normal));
    mesh.vertices.push_back(make_vertex(d, { 0.f, 1.f }, normal));
    mesh.indices.insert(
      mesh.indices.end(),
      { first, first + 1, first + 2, first, first + 2, first + 3 }
    );
  }
} // namespace

MeshData MeshData::triangle() {
  MeshData mesh;
  const glm::vec3 a { -0.5f, -0.5f, 0.f };
  const glm::vec3 b { 0.5f, -0.5f, 0.f };
  const glm::vec3 c { 0.f, 0.5f, 0.f };
  const glm::vec3 normal = glm::normalize(glm::cross(b - a, c - a));
  mesh.vertices = {
    make_vertex(a, { 0.f, 0.f }, normal),
    make_vertex(b, { 1.f, 0.f }, normal),
    make_vertex(c, { 0.5f, 1.f }, normal),
  };
  mesh.indices = { 0, 1, 2 };
  return mesh;
}

MeshData MeshData::quad() {
  MeshData mesh;
  append_face(
    mesh,
    { -0.5f, -0.5f, 0.f },
    { 0.5f, -0.5f, 0.f },
    { 0.5f, 0.5f, 0.f },
    { -0.5f, 0.5f, 0.f }
  );
  return mesh;
}

MeshData MeshData::cube() {
  MeshData mesh;
  constexpr float h = 0.5f;
  append_face(mesh, { -h, -h, h }, { h, -h, h }, { h, h, h }, { -h, h, h });
  append_face(mesh, { h, -h, -h }, { -h, -h, -h }, { -h, h, -h }, { h, h, -h });
  append_face(mesh, { h, -h, h }, { h, -h, -h }, { h, h, -h }, { h, h, h });
  append_face(mesh, { -h, -h, -h }, { -h, -h, h }, { -h, h, h }, { -h, h, -h });
  append_face(mesh, { -h, h, h }, { h, h, h }, { h, h, -h }, { -h, h, -h });
  append_face(mesh, { -h, -h, -h }, { h, -h, -h }, { h, -h, h }, { -h, -h, h });
  return mesh;
}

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
