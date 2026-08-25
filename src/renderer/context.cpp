#include "hierro/renderer/context.hpp"

namespace hierro {

void Context::set_image(ImageId id, Image* image) {
  this->images[id] = image;
}

void Context::set_buffer(BufferId id, Buffer* buffer) {
  this->buffers[id] = buffer;
}

absl::StatusOr<Image*> Context::get_image(ImageId id) {
  if (images.contains(id))
    return images[id];
  return absl::InternalError("cannot find image by id");
}

absl::StatusOr<Buffer*> Context::get_buffer(BufferId id) {
  if (buffers.contains(id))
    return buffers[id];
  return absl::InternalError("cannot find buffer by id");
}

} // namespace hierro
