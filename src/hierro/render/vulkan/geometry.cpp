#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vertex.hpp"
#include <cmath>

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

MeshData MeshData::sphere(uint32_t sectors, uint32_t stacks) {
  MeshData mesh;
  if (sectors < 3) {
    sectors = 3;
  }
  if (stacks < 2) {
    stacks = 2;
  }
  constexpr float radius = 0.5f;
  constexpr float pi = 3.14159265358979323846f;
  for (uint32_t stack = 0; stack <= stacks; ++stack) {
    const float phi = pi * float(stack) / float(stacks);
    const float y = std::cos(phi) * radius;
    const float ring = std::sin(phi) * radius;
    for (uint32_t sector = 0; sector <= sectors; ++sector) {
      const float theta = 2.f * pi * float(sector) / float(sectors);
      const glm::vec3 position { ring * std::cos(theta), y, ring * std::sin(theta) };
      mesh.vertices.push_back(make_vertex(
        position,
        { float(sector) / float(sectors), float(stack) / float(stacks) },
        glm::normalize(position)
      ));
    }
  }
  const uint32_t stride = sectors + 1;
  for (uint32_t stack = 0; stack < stacks; ++stack) {
    for (uint32_t sector = 0; sector < sectors; ++sector) {
      const uint32_t a = stack * stride + sector;
      const uint32_t b = a + stride;
      const uint32_t c = b + 1;
      const uint32_t d = a + 1;
      mesh.indices.insert(mesh.indices.end(), { a, c, b, a, d, c });
    }
  }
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
