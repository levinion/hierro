#include "hierro/render/vulkan/canvas/offscreen_canvas.hpp"
#include "hierro/render/vulkan/format.hpp"
#include "hierro/core/status.hpp"

namespace hierro {

hierro::StatusOr<std::unique_ptr<OffscreenCanvasImpl>>
OffscreenCanvasImpl::create(uint32_t width, uint32_t height, hierro::Format format) {
  if (width == 0 || height == 0) {
    return hierro::InvalidArgument("OffscreenCanvasImpl: extent must be non-zero");
  }
  return std::unique_ptr<OffscreenCanvasImpl>(new OffscreenCanvasImpl(width, height, format));
}

OffscreenCanvasImpl::OffscreenCanvasImpl(uint32_t width, uint32_t height, hierro::Format format) :
  extent_(width, height),
  format_(format) {}

hierro::Extent2D OffscreenCanvasImpl::extent() const {
  return this->extent_;
}

vk::Format OffscreenCanvasImpl::preferred_format() const {
  return hierro::to_vk(this->format_);
}

hierro::StatusOr<std::vector<const char*>> OffscreenCanvasImpl::instance_extensions() const {
  return std::vector<const char*> {};
}

hierro::StatusOr<vk::raii::SurfaceKHR>
OffscreenCanvasImpl::create_surface(vk::raii::Instance&) const {
  return vk::raii::SurfaceKHR(nullptr);
}

hierro::Status OffscreenCanvasImpl::resize(hierro::Extent2D extent) {
  if (extent.width == 0 || extent.height == 0) {
    return hierro::InvalidArgument("OffscreenCanvasImpl::resize: extent must be non-zero");
  }
  this->extent_ = extent;
  this->resized_ = true;
  return hierro::Ok();
}

bool OffscreenCanvasImpl::consume_resized() {
  bool resized = this->resized_;
  this->resized_ = false;
  return resized;
}

} // namespace hierro
