#pragma once

#include <tiny_obj_loader.h>
#include <absl/container/flat_hash_map.h>
#include <tiny_obj_loader.h>
#include <absl/status/status.h>

namespace hierro {

struct Model {
  tinyobj::attrib_t attrib;
  std::vector<tinyobj::shape_t> shapes;
  std::vector<tinyobj::material_t> materials;
  absl::Status load(std::string path);
};
} // namespace hierro
