#pragma once

#include "hierro/core/base/types.hpp"
#include "hierro/ui/ui_draw_list.hpp"

namespace hierro {

class Canvas2D;

// Appends a CPU UiDrawQueue into an active Canvas2D batch without clearing
// previously queued draws (ideal for compositing UI overlays on top of a host
// scene).
void submit_ui_to_canvas(const UiDrawQueue& queue, Canvas2D& canvas);

// Starts a fresh Canvas2D batch for `viewport` and appends `queue`.
void submit_ui_to_canvas(const UiDrawQueue& queue, Canvas2D& canvas, Extent2D viewport);

} // namespace hierro
