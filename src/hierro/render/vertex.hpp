#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

namespace hierro {

struct Vertex {
  glm::vec3 pos;
  glm::vec3 color;
  glm::vec2 tex_coord;

  bool operator==(const Vertex& other) const {
    return pos == other.pos && color == other.color && tex_coord == other.tex_coord;
  }
};

// Device-address shaders consume this packed layout as scalar float arrays.
static_assert(std::is_standard_layout_v<Vertex>);
static_assert(sizeof(Vertex) == 32);
static_assert(offsetof(Vertex, pos) == 0);
static_assert(offsetof(Vertex, color) == 12);
static_assert(offsetof(Vertex, tex_coord) == 24);

// CPU-side index/vertex data, e.g. from Model::parse() before upload.
struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

  static MeshData triangle();
  static MeshData quad();
  static MeshData cube();
};
} // namespace hierro

namespace std {
template<>
struct hash<hierro::Vertex> {
  size_t operator()(hierro::Vertex const& vertex) const {
    return ((hash<glm::vec3>()(vertex.pos) ^ (hash<glm::vec3>()(vertex.color) << 1)) >> 1)
      ^ (hash<glm::vec2>()(vertex.tex_coord) << 1);
  }
};
} // namespace std
