#include <hierro/renderer/model.hpp>
#include <spdlog/spdlog.h>

namespace hierro {

absl::StatusOr<std::unique_ptr<Model>> Model::load(std::string path) {
  auto model = std::make_unique<Model>();
  std::string warn, err;
  if (!tinyobj::LoadObj(
        &model->attrib,
        &model->shapes,
        &model->materials,
        &warn,
        &err,
        path.c_str()
      )) {
    return absl::InternalError("failed to load model: " + path + ": " + warn + err);
  }
  if (!warn.empty()) {
    spdlog::warn("Model::load {} warning: {}", path, warn);
  }
  return model;
}

std::pair<std::vector<Vertex>, std::vector<uint32_t>> Model::parse() {
  absl::flat_hash_map<Vertex, uint32_t> unique_vertices;
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;

  for (const auto& shape : this->shapes) {
    for (const auto& index : shape.mesh.indices) {
      Vertex vertex {};

      auto& attrib = this->attrib;

      if (index.vertex_index < 0) {
        continue;
      }
      size_t vi = static_cast<size_t>(index.vertex_index) * 3;
      if (vi + 2 >= attrib.vertices.size()) {
        continue;
      }
      vertex.pos = { attrib.vertices[vi + 0],
                     attrib.vertices[vi + 1],
                     attrib.vertices[vi + 2] };

      if (
        index.texcoord_index >= 0
        && (size_t)(2 * index.texcoord_index + 1) < attrib.texcoords.size()
      ) {
        vertex.tex_coord = {
          attrib.texcoords[2 * index.texcoord_index + 0],
          1.0f - attrib.texcoords[2 * index.texcoord_index + 1]
        };
      } else {
        vertex.tex_coord = { 0.0f, 0.0f };
      }

      vertex.color = { 1.0f, 1.0f, 1.0f };

      if (unique_vertices.contains(vertex)) {
        auto idx = unique_vertices[vertex];
        indices.push_back(idx);
      } else {
        auto idx = vertices.size();
        vertices.push_back(vertex);
        unique_vertices[vertex] = idx;
        indices.push_back(idx);
      }
    }
  }

  return { vertices, indices };
}
} // namespace hierro
