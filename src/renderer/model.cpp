#include <hierro/renderer/model.hpp>

namespace hierro {

absl::Status Model::load(std::string path) {
  std::string warn, err;
  if (!tinyobj::LoadObj(
        &attrib,
        &shapes,
        &materials,
        &warn,
        &err,
        path.c_str()
      )) {
    return absl::InternalError(warn + err);
  }
  return absl::OkStatus();
}
} // namespace hierro
