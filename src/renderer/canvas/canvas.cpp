#include "hierro/renderer/canvas/canvas.hpp"
#include "hierro/renderer/canvas/offscreen_canvas.hpp"
#include "hierro/renderer/canvas/window_canvas.hpp"
#include "hierro/status.hpp"
#include <type_traits>

namespace hierro {

hierro::StatusOr<std::unique_ptr<Canvas>> Canvas::create(const CanvasSpec& spec) {
  return std::visit(
    [](const auto& s) -> hierro::StatusOr<std::unique_ptr<Canvas>> {
      if (s.width == 0 || s.height == 0) {
        return hierro::InvalidArgument("Canvas::create: extent must be non-zero");
      }
      using T = std::decay_t<decltype(s)>;
      if constexpr (std::is_same_v<T, CanvasSpec::Windowed>) {
        ASSIGN_OR_RETURN(auto c, WindowCanvas::create(s.width, s.height, s.title));
        return std::unique_ptr<Canvas>(std::move(c));
      } else {
        ASSIGN_OR_RETURN(auto c, OffscreenCanvas::create(s.width, s.height, s.format));
        return std::unique_ptr<Canvas>(std::move(c));
      }
    },
    spec.spec
  );
}

} // namespace hierro
