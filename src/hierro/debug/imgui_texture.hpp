#pragma once

#include "hierro/core/types.hpp"
#include <cstdint>
#include <imgui.h>

namespace hierro {

inline ImTextureID pack_sampled_image(SampledImage sampled) {
  return static_cast<ImTextureID>((uint64_t(sampled.sampler) << 32) | uint64_t(sampled.image));
}

inline SampledImage unpack_sampled_image(ImTextureID texture) {
  const uint64_t value = static_cast<uint64_t>(texture);
  return SampledImage {
    static_cast<uint32_t>(value & 0xFFFFFFFFu),
    static_cast<uint32_t>(value >> 32),
  };
}

} // namespace hierro
