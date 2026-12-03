#pragma once

#include "hierro/status.hpp"
#include <tiny_obj_loader.h>
#include <filesystem>
#include "hierro/renderer/vertex.hpp"

namespace hierro {

struct Model {
  tinyobj::attrib_t attrib;
  std::vector<tinyobj::shape_t> shapes;
  std::vector<tinyobj::material_t> materials;
  static hierro::StatusOr<std::unique_ptr<Model>> load(const std::filesystem::path& path);
  MeshData parse();
};
} // namespace hierro
