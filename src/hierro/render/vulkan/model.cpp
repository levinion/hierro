#include <hierro/render/vulkan/model.hpp>
#include <filesystem>
#include <unordered_map>
#include <spdlog/spdlog.h>

namespace hierro {

hierro::StatusOr<std::unique_ptr<Model>> Model::load(const std::filesystem::path& path) {
  auto model = std::make_unique<Model>();
  std::string warn, err;
  std::string path_str = path.string();
  if (!tinyobj::LoadObj(
        &model->attrib,
        &model->shapes,
        &model->materials,
        &warn,
        &err,
        path_str.c_str()
      )) {
    return hierro::IoError("failed to load model: " + path_str + ": " + warn + err);
  }
  if (!warn.empty()) {
    spdlog::warn("Model::load {} warning: {}", path_str, warn);
  }
  return model;
}

MeshData Model::parse() {
  std::unordered_map<Vertex, uint32_t> unique_vertices;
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
      vertex.pos = { attrib.vertices[vi + 0], attrib.vertices[vi + 1], attrib.vertices[vi + 2] };

      if (
        index.texcoord_index >= 0
        && (size_t)(2 * index.texcoord_index + 1) < attrib.texcoords.size()
      ) {
        vertex.tex_coord = { attrib.texcoords[2 * index.texcoord_index + 0],
                             1.0f - attrib.texcoords[2 * index.texcoord_index + 1] };
      } else {
        vertex.tex_coord = { 0.0f, 0.0f };
      }

      vertex.color = { 1.0f, 1.0f, 1.0f };

      if (unique_vertices.contains(vertex)) {
        indices.push_back(unique_vertices[vertex]);
      } else {
        auto idx = static_cast<uint32_t>(vertices.size());
        vertices.push_back(vertex);
        unique_vertices[vertex] = idx;
        indices.push_back(idx);
      }
    }
  }

  return { std::move(vertices), std::move(indices) };
}
} // namespace hierro
