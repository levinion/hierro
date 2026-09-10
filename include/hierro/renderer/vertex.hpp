#pragma once

#include <cstdint>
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

// CPU-side index/vertex data, e.g. from Model::parse() before upload.
struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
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
