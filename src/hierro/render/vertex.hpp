#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

namespace hierro {

struct Vertex {
  glm::vec3 pos { 0.f };
  glm::vec3 color { 1.f };
  glm::vec2 tex_coord { 0.f };
  glm::vec3 normal { 0.f, 0.f, 1.f };
  // w stores bitangent handedness (+/-1).
  glm::vec4 tangent { 1.f, 0.f, 0.f, 1.f };

  bool operator==(const Vertex& other) const {
    return pos == other.pos && color == other.color && tex_coord == other.tex_coord
      && normal == other.normal && tangent == other.tangent;
  }
};

// Device-address shaders consume this packed layout as scalar float arrays.
static_assert(std::is_standard_layout_v<Vertex>);
static_assert(sizeof(Vertex) == 60);
static_assert(offsetof(Vertex, pos) == 0);
static_assert(offsetof(Vertex, color) == 12);
static_assert(offsetof(Vertex, tex_coord) == 24);
static_assert(offsetof(Vertex, normal) == 32);
static_assert(offsetof(Vertex, tangent) == 44);

// Optional per-vertex skinning stream. Kept separate from Vertex so static
// meshes retain the exact 60-byte vertex layout.
struct alignas(16) SkinVertex {
  uint32_t joints[4] { 0, 0, 0, 0 };
  float weights[4] { 0.f, 0.f, 0.f, 0.f };
};

static_assert(sizeof(SkinVertex) == 32);

// Local-space mesh bounds computed from the uploaded vertex positions.
struct MeshBounds {
  glm::vec3 aabb_min { 0.f };
  glm::vec3 aabb_max { 0.f };
  glm::vec3 sphere_center { 0.f };
  float sphere_radius = 0.f;
  bool valid = false;
};

// CPU-side index/vertex data, e.g. generated shapes or glTF before upload.
struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<SkinVertex> skin_weights;

  static MeshData triangle();
  static MeshData quad();
  static MeshData cube();
  static MeshData sphere(uint32_t sectors = 32, uint32_t stacks = 16);
  static MeshData
  plane(float width = 1.f, float depth = 1.f, uint32_t subdiv_x = 1, uint32_t subdiv_z = 1);
  static MeshData cylinder(float radius = 0.5f, float height = 1.f, uint32_t segments = 24);
  static MeshData
  capsule(float radius = 0.35f, float height = 1.f, uint32_t segments = 24, uint32_t rings = 8);
  static MeshData torus(
    float major_radius = 0.5f,
    float minor_radius = 0.2f,
    uint32_t major_segments = 24,
    uint32_t minor_segments = 16
  );
};

// Builds per-vertex tangents from triangle positions and UV derivatives. Missing
// or degenerate UVs fall back to an orthogonal basis around the vertex normal.
void compute_tangents(MeshData& mesh);

} // namespace hierro

namespace std {
template<>
struct hash<hierro::Vertex> {
  size_t operator()(hierro::Vertex const& vertex) const {
    size_t value = ((hash<glm::vec3>()(vertex.pos) ^ (hash<glm::vec3>()(vertex.color) << 1)) >> 1)
      ^ (hash<glm::vec2>()(vertex.tex_coord) << 1);
    value = (value ^ (hash<glm::vec3>()(vertex.normal) << 1)) >> 1;
    return value ^ (hash<glm::vec4>()(vertex.tangent) << 1);
  }
};
} // namespace std
