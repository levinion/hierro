#include <hierro/renderer/model.hpp>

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
    return absl::InternalError(warn + err);
  }
  return model;
}

std::pair<std::vector<Vertex>, std::vector<uint16_t>> Model::parse() {
  static absl::flat_hash_map<Vertex, uint32_t> unique_vertices;
  std::vector<Vertex> vertices;
  std::vector<uint16_t> indices;

  for (const auto& shape : this->shapes) {
    for (const auto& index : shape.mesh.indices) {
      Vertex vertex {};

      auto& attrib = this->attrib;

      vertex.pos = { attrib.vertices[3 * index.vertex_index + 0],
                     attrib.vertices[3 * index.vertex_index + 1],
                     attrib.vertices[3 * index.vertex_index + 2] };

      vertex.tex_coord = { attrib.texcoords[2 * index.texcoord_index + 0],
                           1.0f
                             - attrib.texcoords[2 * index.texcoord_index + 1] };

      vertex.color = { 1.0f, 1.0f, 1.0f };

      if (unique_vertices.contains(vertex)) {
        auto index = unique_vertices[vertex];
        indices.push_back(index);
      } else {
        auto index = vertices.size();
        vertices.push_back(vertex);
        unique_vertices[vertex] = index;
        indices.push_back(index);
      }
    }
  }

  return { vertices, indices };
}
} // namespace hierro
