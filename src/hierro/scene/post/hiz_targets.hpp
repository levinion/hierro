#pragma once

#include "hierro/render/rhi/resource_id.hpp"
#include <vector>

namespace hierro {

struct HiZBuildSet {};

struct HiZTargets {
  std::vector<ImageId> levels;
  std::vector<ImageId> prev_levels;
  std::vector<PassId> prev_passes;
  std::vector<PassId> passes;
};

} // namespace hierro
