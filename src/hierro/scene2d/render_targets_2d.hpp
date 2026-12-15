#pragma once

#include "hierro/render/resource_id.hpp"
#include <vector>

namespace hierro {

struct Scene2dTargets {
  ImageId hdr_color = INVALID_IMAGE_ID;
  ImageId final_color = INVALID_IMAGE_ID;
  PassId sprite_pass = INVALID_PASS_ID;
  PassId post_composite_pass = INVALID_PASS_ID;
  PassId bloom_prefilter_pass = INVALID_PASS_ID;
  std::vector<PassId> bloom_passes;
  std::vector<PassId> hdr_writers;
};

struct ComputeCanvas2dTargets {
  ImageId current_output = INVALID_IMAGE_ID;
};

} // namespace hierro
