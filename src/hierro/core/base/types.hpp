#pragma once
#include <cstdint>

namespace hierro {

// Backend-free 2D extent for user code; converted at the engine boundary.
struct Extent2D {
  uint32_t width = 0;
  uint32_t height = 0;

  bool operator==(const Extent2D&) const = default;
};

// Backend-free 2D rectangle (top-left origin, signed origin) for sub-region
// upload/readback APIs; converted at the engine boundary.
struct Rect2D {
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;

  bool operator==(const Rect2D&) const = default;
};

// Backend-free floating-point 2D rectangle for pixel-space canvas draws.
struct Rect2DF {
  float x = 0.f;
  float y = 0.f;
  float width = 0.f;
  float height = 0.f;
};

// Opaque buffer-device-address.
using GpuAddress = uint64_t;

enum class SampleCount : uint8_t { e1 = 1, e2 = 2, e4 = 4, e8 = 8 };

enum class Format : uint32_t {
  eUndefined = 0,
  eR8Unorm,
  eR8G8B8A8Unorm,
  eR8G8B8A8Srgb,
  eB8G8R8A8Unorm,
  eB8G8R8A8Srgb,
  eR16G16B16A16F, // HDR render targets (screen-space radiance, bloom, …)
  eR16G16B16A16Sfloat = eR16G16B16A16F, // explicit float spelling
  eR32G32B32A32F, // full-precision HDR data (screen-space AOVs, env probes)
  eR32G32Sfloat, // two-channel float (BRDF LUT, Hi-Z min/max)
  eR32Sfloat, // single-channel float (linear depth, ray length, …)
  eD32Sfloat,
  eD16Unorm,
  eD32SfloatS8Uint,
  // 10-bit packed DRM/Wayland output formats (4 bytes per texel). Appended
  // after the existing values to keep their numeric identities stable.
  eA2B10G10R10UnormPack32, // DRM_FORMAT_ABGR2101010 / XBGR2101010
  eA2R10G10B10UnormPack32, // DRM_FORMAT_ARGB2101010 / XRGB2101010
  eR16G16F, // two-channel half float (GTAO raw ao + linear depth)
  eR8G8Unorm, // two-channel 8-bit
  eR16Sfloat, // single-channel half float
};

struct MeshAddress {
  GpuAddress verts = 0;
  GpuAddress indices = 0;
  uint32_t index_count = 0;
  uint64_t skin_weights = 0;
};

// Bound bindless descriptor indices, ready for push data.
struct SampledImage {
  uint32_t image = UINT32_MAX;
  uint32_t sampler = UINT32_MAX;
};

// A sampler preset. Construct via the static factories, e.g.
// Sampler::linear_clamp(); the engine maps each to native sampler state and caches
// the resulting bindless descriptor.
class Sampler {
public:
  enum class Preset : uint32_t {
    eLinearClamp = 0, // trilinear, clamp to edge, all mips
  };

  static constexpr Sampler linear_clamp() {
    return Sampler(Preset::eLinearClamp);
  }

  static const Sampler eLinearClamp;

  constexpr Preset preset() const {
    return this->preset_;
  }

private:
  constexpr explicit Sampler(Preset preset) : preset_(preset) {}

  Preset preset_;
};

inline const Sampler Sampler::eLinearClamp = Sampler::linear_clamp();

} // namespace hierro
