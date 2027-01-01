#include "hierro/render/vulkan/device/vulkan_internal.hpp"
#include "hierro/render/app/vertex.hpp"
#include <algorithm>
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

void compute_tangents(MeshData& mesh) {
  const size_t vertex_count = mesh.vertices.size();
  if (vertex_count == 0) {
    return;
  }
  std::vector<glm::vec3> tangent_sums(vertex_count, glm::vec3(0.f));
  std::vector<glm::vec3> bitangent_sums(vertex_count, glm::vec3(0.f));

  for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
    const uint32_t index0 = mesh.indices[i + 0];
    const uint32_t index1 = mesh.indices[i + 1];
    const uint32_t index2 = mesh.indices[i + 2];
    if (index0 >= vertex_count || index1 >= vertex_count || index2 >= vertex_count) {
      continue;
    }
    const Vertex& a = mesh.vertices[index0];
    const Vertex& b = mesh.vertices[index1];
    const Vertex& c = mesh.vertices[index2];
    const glm::vec3 edge1 = b.pos - a.pos;
    const glm::vec3 edge2 = c.pos - a.pos;
    const glm::vec2 delta_uv1 = b.tex_coord - a.tex_coord;
    const glm::vec2 delta_uv2 = c.tex_coord - a.tex_coord;
    const float determinant = delta_uv1.x * delta_uv2.y - delta_uv1.y * delta_uv2.x;
    if (std::abs(determinant) < 1e-12f) {
      continue;
    }
    const float inverse = 1.f / determinant;
    const glm::vec3 tangent = (edge1 * delta_uv2.y - edge2 * delta_uv1.y) * inverse;
    const glm::vec3 bitangent = (edge2 * delta_uv1.x - edge1 * delta_uv2.x) * inverse;
    tangent_sums[index0] += tangent;
    tangent_sums[index1] += tangent;
    tangent_sums[index2] += tangent;
    bitangent_sums[index0] += bitangent;
    bitangent_sums[index1] += bitangent;
    bitangent_sums[index2] += bitangent;
  }

  for (size_t i = 0; i < vertex_count; ++i) {
    Vertex& vertex = mesh.vertices[i];
    glm::vec3 normal = vertex.normal;
    const float normal_length = glm::length(normal);
    normal = normal_length > 1e-8f ? normal / normal_length : glm::vec3(0.f, 0.f, 1.f);
    vertex.normal = normal;

    glm::vec3 tangent = tangent_sums[i] - normal * glm::dot(normal, tangent_sums[i]);
    if (glm::length(tangent) < 1e-8f) {
      const glm::vec3 axis =
        std::abs(normal.x) < 0.9f ? glm::vec3(1.f, 0.f, 0.f) : glm::vec3(0.f, 1.f, 0.f);
      tangent = glm::cross(normal, axis);
    }
    tangent = glm::normalize(tangent);
    const glm::vec3 bitangent = bitangent_sums[i];
    const float handedness = glm::dot(glm::cross(normal, tangent), bitangent) < 0.f ? -1.f : 1.f;
    vertex.tangent = glm::vec4(tangent, handedness);
  }
}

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
  compute_tangents(mesh);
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
  compute_tangents(mesh);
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
  compute_tangents(mesh);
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
  compute_tangents(mesh);
  return mesh;
}

MeshData MeshData::plane(float width, float depth, uint32_t subdiv_x, uint32_t subdiv_z) {
  MeshData mesh;
  const uint32_t x_count = std::max(subdiv_x, 1u);
  const uint32_t z_count = std::max(subdiv_z, 1u);
  const float safe_width = width;
  const float safe_depth = depth;
  for (uint32_t z = 0; z <= z_count; ++z) {
    const float v = float(z) / float(z_count);
    for (uint32_t x = 0; x <= x_count; ++x) {
      const float u = float(x) / float(x_count);
      const glm::vec3 position((u - 0.5f) * safe_width, 0.f, (v - 0.5f) * safe_depth);
      mesh.vertices.push_back(make_vertex(position, { u, v }, { 0.f, 1.f, 0.f }));
    }
  }
  const uint32_t stride = x_count + 1;
  for (uint32_t z = 0; z < z_count; ++z) {
    for (uint32_t x = 0; x < x_count; ++x) {
      const uint32_t a = z * stride + x;
      const uint32_t b = a + 1;
      const uint32_t c = a + stride + 1;
      const uint32_t d = a + stride;
      mesh.indices.insert(mesh.indices.end(), { a, d, c, a, c, b });
    }
  }
  compute_tangents(mesh);
  return mesh;
}

MeshData MeshData::cylinder(float radius, float height, uint32_t segments) {
  MeshData mesh;
  const uint32_t count = std::max(segments, 3u);
  const float safe_radius = std::max(radius, 0.0001f);
  const float safe_height = height;
  constexpr float pi = 3.14159265358979323846f;
  const float half_height = safe_height * 0.5f;
  for (uint32_t i = 0; i <= count; ++i) {
    const float u = float(i) / float(count);
    const float theta = u * 2.f * pi;
    const glm::vec3 normal(std::cos(theta), 0.f, std::sin(theta));
    const glm::vec3 position = normal * safe_radius;
    mesh.vertices.push_back(
      make_vertex({ position.x, -half_height, position.z }, { u, 0.f }, normal)
    );
    mesh.vertices.push_back(
      make_vertex({ position.x, half_height, position.z }, { u, 1.f }, normal)
    );
  }
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t a = i * 2;
    const uint32_t b = a + 2;
    mesh.indices.insert(mesh.indices.end(), { a, a + 1, b, a + 1, b + 1, b });
  }
  const uint32_t top_center = static_cast<uint32_t>(mesh.vertices.size());
  mesh.vertices.push_back(
    make_vertex({ 0.f, half_height, 0.f }, { 0.5f, 0.5f }, { 0.f, 1.f, 0.f })
  );
  const uint32_t top_ring = static_cast<uint32_t>(mesh.vertices.size());
  for (uint32_t i = 0; i <= count; ++i) {
    const float u = float(i) / float(count);
    const float theta = u * 2.f * pi;
    mesh.vertices.push_back(make_vertex(
      { std::cos(theta) * safe_radius, half_height, std::sin(theta) * safe_radius },
      { u, 0.f },
      { 0.f, 1.f, 0.f }
    ));
  }
  for (uint32_t i = 0; i < count; ++i) {
    mesh.indices.insert(mesh.indices.end(), { top_center, top_ring + i + 1, top_ring + i });
  }
  const uint32_t bottom_center = static_cast<uint32_t>(mesh.vertices.size());
  mesh.vertices.push_back(
    make_vertex({ 0.f, -half_height, 0.f }, { 0.5f, 0.5f }, { 0.f, -1.f, 0.f })
  );
  const uint32_t bottom_ring = static_cast<uint32_t>(mesh.vertices.size());
  for (uint32_t i = 0; i <= count; ++i) {
    const float u = float(i) / float(count);
    const float theta = u * 2.f * pi;
    mesh.vertices.push_back(make_vertex(
      { std::cos(theta) * safe_radius, -half_height, std::sin(theta) * safe_radius },
      { u, 0.f },
      { 0.f, -1.f, 0.f }
    ));
  }
  for (uint32_t i = 0; i < count; ++i) {
    mesh.indices.insert(
      mesh.indices.end(),
      { bottom_center, bottom_ring + i, bottom_ring + i + 1 }
    );
  }
  compute_tangents(mesh);
  return mesh;
}

MeshData MeshData::capsule(float radius, float height, uint32_t segments, uint32_t rings) {
  MeshData mesh;
  const uint32_t segment_count = std::max(segments, 3u);
  const uint32_t ring_count = std::max(rings, 2u);
  const float safe_radius = std::max(radius, 0.0001f);
  const float body_height = std::max(height - safe_radius * 2.f, 0.f);
  const float body_half = body_height * 0.5f;
  constexpr float pi = 3.14159265358979323846f;

  if (body_height > 0.f) {
    for (uint32_t i = 0; i <= segment_count; ++i) {
      const float u = float(i) / float(segment_count);
      const float theta = u * 2.f * pi;
      const glm::vec3 normal(std::cos(theta), 0.f, std::sin(theta));
      const glm::vec3 position = normal * safe_radius;
      mesh.vertices.push_back(
        make_vertex({ position.x, -body_half, position.z }, { u, 0.f }, normal)
      );
      mesh.vertices.push_back(
        make_vertex({ position.x, body_half, position.z }, { u, 1.f }, normal)
      );
    }
    for (uint32_t i = 0; i < segment_count; ++i) {
      const uint32_t a = i * 2;
      const uint32_t b = a + 2;
      mesh.indices.insert(mesh.indices.end(), { a, a + 1, b, a + 1, b + 1, b });
    }
  }

  const auto append_hemisphere = [&](float center_y, bool top) {
    const uint32_t first = static_cast<uint32_t>(mesh.vertices.size());
    for (uint32_t ring = 0; ring <= ring_count; ++ring) {
      const float t = float(ring) / float(ring_count);
      const float phi = top ? t * pi * 0.5f : -pi * 0.5f + t * pi * 0.5f;
      const float y = center_y + std::sin(phi) * safe_radius;
      const float ring_radius = std::cos(phi) * safe_radius;
      for (uint32_t segment = 0; segment <= segment_count; ++segment) {
        const float u = float(segment) / float(segment_count);
        const float theta = u * 2.f * pi;
        const glm::vec3 normal(
          std::cos(phi) * std::cos(theta),
          std::sin(phi),
          std::cos(phi) * std::sin(theta)
        );
        mesh.vertices.push_back(make_vertex(
          { std::cos(theta) * ring_radius, y, std::sin(theta) * ring_radius },
          { u, t },
          normal
        ));
      }
    }
    const uint32_t stride = segment_count + 1;
    for (uint32_t ring = 0; ring < ring_count; ++ring) {
      for (uint32_t segment = 0; segment < segment_count; ++segment) {
        const uint32_t a = first + ring * stride + segment;
        const uint32_t b = a + stride;
        mesh.indices.insert(mesh.indices.end(), { a, b, b + 1, a, b + 1, a + 1 });
      }
    }
  };

  append_hemisphere(-body_half, false);
  append_hemisphere(body_half, true);
  compute_tangents(mesh);
  return mesh;
}

MeshData MeshData::torus(
  float major_radius,
  float minor_radius,
  uint32_t major_segments,
  uint32_t minor_segments
) {
  MeshData mesh;
  const uint32_t major_count = std::max(major_segments, 3u);
  const uint32_t minor_count = std::max(minor_segments, 3u);
  const float safe_major = std::max(major_radius, 0.0001f);
  const float safe_minor = std::max(minor_radius, 0.0001f);
  constexpr float pi = 3.14159265358979323846f;
  for (uint32_t major = 0; major <= major_count; ++major) {
    const float u = float(major) / float(major_count);
    const float theta = u * 2.f * pi;
    for (uint32_t minor = 0; minor <= minor_count; ++minor) {
      const float v = float(minor) / float(minor_count);
      const float phi = v * 2.f * pi;
      const glm::vec3 normal(
        std::cos(phi) * std::cos(theta),
        std::sin(phi),
        std::cos(phi) * std::sin(theta)
      );
      const glm::vec3 center(std::cos(theta) * safe_major, 0.f, std::sin(theta) * safe_major);
      mesh.vertices.push_back(make_vertex(center + normal * safe_minor, { u, v }, normal));
    }
  }
  const uint32_t stride = minor_count + 1;
  for (uint32_t major = 0; major < major_count; ++major) {
    for (uint32_t minor = 0; minor < minor_count; ++minor) {
      const uint32_t a = major * stride + minor;
      const uint32_t b = a + stride;
      const uint32_t c = b + 1;
      const uint32_t d = a + 1;
      mesh.indices.insert(mesh.indices.end(), { a, c, b, a, d, c });
    }
  }
  compute_tangents(mesh);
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
  if (this->impl_->skin_weights_buffer) {
    address.skin_weights = this->impl_->skin_weights_buffer->get_address();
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
