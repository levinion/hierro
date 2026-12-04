#pragma once

#include <cstdint>

namespace hierro {

struct CullingStats {
  uint32_t total_draws = 0;
  uint32_t frustum_culled = 0;
  uint32_t occlusion_culled = 0;
  uint32_t visible_draws = 0;
};

} // namespace hierro
