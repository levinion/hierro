#include "hierro/renderer/canvas/offscreen_canvas.hpp"
#include "hierro/renderer/format.hpp"
#include "hierro/status.hpp"

namespace hierro {

hierro::StatusOr<std::unique_ptr<OffscreenCanvas>>
OffscreenCanvas::create(uint32_t width, uint32_t height, hierro::Format format) {
  if (width == 0 || height == 0) {
    return hierro::InvalidArgument("OffscreenCanvas: extent must be non-zero");
  }
  return std::unique_ptr<OffscreenCanvas>(new OffscreenCanvas(width, height, format));
}

OffscreenCanvas::OffscreenCanvas(uint32_t width, uint32_t height, hierro::Format format) :
  extent_(width, height),
  format_(format) {}

hierro::Extent2D OffscreenCanvas::extent() const {
  return this->extent_;
}

vk::Format OffscreenCanvas::preferred_format() const {
  return hierro::to_vk(this->format_);
}

hierro::StatusOr<std::vector<const char*>> OffscreenCanvas::instance_extensions() const {
  return std::vector<const char*> {};
}

hierro::StatusOr<vk::raii::SurfaceKHR> OffscreenCanvas::create_surface(vk::raii::Instance&) {
  return vk::raii::SurfaceKHR(nullptr);
}

} // namespace hierro
