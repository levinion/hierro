#pragma once

#include "hierro/render/resource_id.hpp"
#include <vector>

namespace hierro {

struct HiZTargets {
  std::vector<ImageId> levels;
  std::vector<ImageId> prev_levels;
  std::vector<PassId> prev_passes;
  std::vector<PassId> passes;
};

} // namespace hierro
