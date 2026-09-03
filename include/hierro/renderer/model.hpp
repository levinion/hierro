#pragma once

#include <absl/status/statusor.h>
#include <tiny_obj_loader.h>
#include <absl/container/flat_hash_map.h>
#include "hierro/renderer/vertex.hpp"

namespace hierro {

struct Model {
  tinyobj::attrib_t attrib;
  std::vector<tinyobj::shape_t> shapes;
  std::vector<tinyobj::material_t> materials;
  static absl::StatusOr<std::unique_ptr<Model>> load(std::string path);
  std::pair<std::vector<Vertex>, std::vector<uint32_t>> parse();
};
} // namespace hierro
