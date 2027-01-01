#pragma once

#include "hierro/core/base/types.hpp"
#include <cstdint>
#include <vector>

namespace hierro {

// Native 8-bit 4-channel bytes in `format`'s channel order (see
// format.hpp for RGBA vs BGRA), top-left origin. Encoding lives outside
// libhierro.
struct ReadbackImage {
  std::vector<uint8_t> pixels;
  uint32_t width = 0;
  uint32_t height = 0;
  Format format = Format::eUndefined;

  [[nodiscard]] bool empty() const {
    return this->pixels.empty();
  }
};

} // namespace hierro
