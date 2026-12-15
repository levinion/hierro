#pragma once

#include <cstdint>

namespace hierro {

struct CullingStats {
  uint32_t total_draws = 0;
  uint32_t frustum_culled = 0;
  uint32_t occlusion_culled = 0;
  uint32_t visible_draws = 0;
  bool gpu_driven_active = false;
  uint32_t gpu_opaque_draws = 0;
  uint32_t gpu_mask_draws = 0;
  uint32_t mdi_draw_calls = 0;
};

struct HiZCullingSettings {
  bool enabled = true;
};

struct OcclusionCullingSettings {
  bool enabled = true;
};

// Lightweight marker consumed by the debug overlay.
struct OcclusionCullingInfo {
  bool hardware_query = false;
  bool two_phase_hiz = false;
  bool gpu_driven = false;
};

} // namespace hierro
