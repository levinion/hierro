#pragma once

#include <string>
#include <unordered_map>
#include "hierro/renderer/image.hpp"

namespace hierro {

class Context {
public:
  absl::StatusOr<Image*> get_image(std::string name);
  absl::StatusOr<Buffer*> get_buffer(std::string name);

  void set_image(std::string name, Image* image);
  void set_buffer(std::string name, Buffer* buffer);

private:
  std::unordered_map<std::string, Image*> images;
  std::unordered_map<std::string, Buffer*> buffers;
};

} // namespace hierro
