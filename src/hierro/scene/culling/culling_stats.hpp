#pragma once

#include <cstdint>

namespace hierro {

struct CullingStats {
  uint32_t total_draws = 0;
  uint32_t frustum_culled = 0;
  uint32_t occlusion_culled = 0;
  uint32_t visible_draws = 0;
};

// Lightweight marker consumed by the debug overlay.
struct OcclusionCullingInfo {
  bool hardware_query = false;
  bool two_phase_hiz = false;
};

} // namespace hierro
