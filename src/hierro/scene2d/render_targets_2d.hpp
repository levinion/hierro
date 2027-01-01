#pragma once

#include "hierro/render/rhi/resource_id.hpp"
#include <vector>

namespace hierro {

struct Scene2dTargets {
  ImageId hdr_color = ImageId{};
  ImageId final_color = ImageId{};
  PassId sprite_pass = PassId{};
  PassId post_composite_pass = PassId{};
  PassId bloom_prefilter_pass = PassId{};
  std::vector<PassId> bloom_passes;
  std::vector<PassId> hdr_writers;
};

struct ComputeCanvas2dTargets {
  ImageId current_output = ImageId{};
};

} // namespace hierro
