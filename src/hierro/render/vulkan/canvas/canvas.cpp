#include "hierro/render/canvas.hpp"
#include "hierro/render/vulkan/canvas/canvas_internal.hpp"
#include "hierro/render/vulkan/canvas/offscreen_canvas.hpp"
#include "hierro/render/vulkan/canvas/window_canvas.hpp"
#include "hierro/core/status.hpp"
#include <type_traits>

namespace hierro {

hierro::Status CanvasImpl::resize(hierro::Extent2D) {
  return hierro::Unsupported("this canvas does not support explicit resizing");
}

Canvas::Canvas() : impl_(std::make_unique<Impl>()) {}

Canvas::~Canvas() = default;

Canvas::Canvas(Canvas&&) noexcept = default;

Canvas& Canvas::operator=(Canvas&&) noexcept = default;

hierro::Extent2D Canvas::extent() const {
  return this->impl_->impl->extent();
}

bool Canvas::poll() {
  return this->impl_->impl->poll();
}

bool Canvas::consume_resized() {
  return this->impl_->impl->consume_resized();
}

bool Canvas::is_minimized() const {
  return this->impl_->impl->is_minimized();
}

hierro::Status Canvas::resize(hierro::Extent2D extent) {
  return this->impl_->impl->resize(extent);
}

void Canvas::drain_input(InputBatch& out) {
  this->impl_->impl->drain_input(out);
}

void Canvas::set_cursor_locked(bool locked) {
  this->impl_->impl->set_cursor_locked(locked);
}

glm::vec2 Canvas::content_scale() const {
  return this->impl_->impl->content_scale();
}

hierro::StatusOr<std::unique_ptr<Canvas>> Canvas::create(const CanvasSpec& spec) {
  return std::visit(
    [](const auto& s) -> hierro::StatusOr<std::unique_ptr<Canvas>> {
      if (s.width == 0 || s.height == 0) {
        return hierro::InvalidArgument("Canvas::create: extent must be non-zero");
      }
      auto canvas = std::unique_ptr<Canvas>(new Canvas());
      using T = std::decay_t<decltype(s)>;
      if constexpr (std::is_same_v<T, CanvasSpec::Windowed>) {
        ASSIGN_OR_RETURN(canvas->impl_->impl, WindowCanvasImpl::create(s.width, s.height, s.title));
      } else {
        ASSIGN_OR_RETURN(
          canvas->impl_->impl,
          OffscreenCanvasImpl::create(s.width, s.height, s.format)
        );
      }
      return canvas;
    },
    spec.spec
  );
}

Canvas::Impl& CanvasInternal::get(Canvas& canvas) {
  return *canvas.impl_;
}

const Canvas::Impl& CanvasInternal::get(const Canvas& canvas) {
  return *canvas.impl_;
}

Canvas::Impl& CanvasInternal::get(Canvas* canvas) {
  return *canvas->impl_;
}

const Canvas::Impl& CanvasInternal::get(const Canvas* canvas) {
  return *canvas->impl_;
}

} // namespace hierro
