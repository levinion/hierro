#include "hierro/renderer/context.hpp"

namespace hierro {

void Context::set_image(std::string name, Image* image) {
  this->images[name] = image;
}

void Context::set_buffer(std::string name, Buffer* buffer) {
  this->buffers[name] = buffer;
}

absl::StatusOr<Image*> Context::get_image(std::string name) {
  if (this->images.contains(name))
    return this->images[name];
  return absl::InternalError("cannot find such image");
}

absl::StatusOr<Buffer*> Context::get_buffer(std::string name) {
  if (this->buffers.contains(name))
    return this->buffers[name];
  return absl::InternalError("cannot find such buffer");
}

} // namespace hierro
