#pragma once

#include "hierro/render/resource_id.hpp"

namespace hierro {

struct GbufferTargets {
  ImageId albedo {};
  ImageId normal {};
  ImageId material {};
  PassId deferred_lighting_pass {};
};

} // namespace hierro
