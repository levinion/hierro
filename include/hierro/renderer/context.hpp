#pragma once

#include <unordered_map>
#include "hierro/renderer/image.hpp"
#include "hierro/renderer/resource_manager.hpp"

namespace hierro {

class Context {
public:
  absl::StatusOr<Image*> get_image(ImageId id);
  absl::StatusOr<Buffer*> get_buffer(BufferId id);
  void set_image(ImageId id, Image* image);
  void set_buffer(BufferId id, Buffer* buffer);

private:
  std::unordered_map<ImageId, Image*> images;
  std::unordered_map<BufferId, Buffer*> buffers;
};

} // namespace hierro
