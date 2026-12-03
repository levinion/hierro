#include <hierro/render/vulkan/model.hpp>
#include <array>
#include <filesystem>
#include <glm/glm.hpp>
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
  auto& attrib = this->attrib;

  for (const auto& shape : this->shapes) {
    const auto& mesh_indices = shape.mesh.indices;
    for (size_t i = 0; i + 2 < mesh_indices.size(); i += 3) {
      std::array<glm::vec3, 3> positions;
      bool valid_triangle = true;
      for (size_t corner = 0; corner < 3; ++corner) {
        const auto& index = mesh_indices[i + corner];
        if (index.vertex_index < 0) {
          valid_triangle = false;
          break;
        }
        const size_t vi = static_cast<size_t>(index.vertex_index) * 3;
        if (vi + 2 >= attrib.vertices.size()) {
          valid_triangle = false;
          break;
        }
        positions[corner] = {
          attrib.vertices[vi + 0],
          attrib.vertices[vi + 1],
          attrib.vertices[vi + 2],
        };
      }
      if (!valid_triangle) {
        continue;
      }

      glm::vec3 face_normal = glm::cross(positions[1] - positions[0], positions[2] - positions[0]);
      if (glm::dot(face_normal, face_normal) > 0.000001f) {
        face_normal = glm::normalize(face_normal);
      } else {
        face_normal = { 0.f, 0.f, 1.f };
      }

      for (size_t corner = 0; corner < 3; ++corner) {
        const auto& index = mesh_indices[i + corner];
        Vertex vertex {};
        vertex.pos = positions[corner];

        if (
          index.texcoord_index >= 0
          && (size_t)(2 * index.texcoord_index + 1) < attrib.texcoords.size()
        ) {
          vertex.tex_coord = { attrib.texcoords[2 * index.texcoord_index + 0],
                               1.0f - attrib.texcoords[2 * index.texcoord_index + 1] };
        }
        vertex.color = { 1.0f, 1.0f, 1.0f };

        if (
          index.normal_index >= 0 && (size_t)(3 * index.normal_index + 2) < attrib.normals.size()
        ) {
          vertex.normal = {
            attrib.normals[3 * index.normal_index + 0],
            attrib.normals[3 * index.normal_index + 1],
            attrib.normals[3 * index.normal_index + 2],
          };
        } else {
          vertex.normal = face_normal;
        }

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
  }

  MeshData mesh { std::move(vertices), std::move(indices) };
  compute_tangents(mesh);
  return mesh;
}
} // namespace hierro
