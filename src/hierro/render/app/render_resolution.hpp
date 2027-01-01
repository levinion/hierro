#pragma once

#include "hierro/core/base/types.hpp"
#include <optional>
#include <string_view>

namespace hierro {

struct RenderResolutionParseResult {
  bool valid = false;
  std::optional<Extent2D> extent;
};

// Parses "native" (case-insensitive) or "<width>x<height>" with non-zero
// dimensions. "native" yields a valid result with an empty extent.
RenderResolutionParseResult parse_render_resolution(std::string_view value);

} // namespace hierro
