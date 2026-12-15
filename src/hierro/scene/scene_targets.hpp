#pragma once

#include "hierro/render/resource_id.hpp"

namespace hierro {

struct SceneTargets {
  ImageId hdr_color {};
  ImageId main_depth {};
  ImageId msaa_color {};
  ImageId final_color {};

  PassId main_pass {};
  PassId main_phase2_pass {};
  PassId skybox_pass {};
};

} // namespace hierro
