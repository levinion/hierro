#pragma once

#include "hierro/render/rhi/resource_id.hpp"

namespace hierro {

struct SceneTargets {
  // Static main-scene HDR color buffer. Written by Startup main-scene passes
  // (Skybox / Transparent / Material / Gizmos / Effects3d) and used as the
  // SceneColorChain input seed.
  ImageId base_hdr_color {};
  // Final HDR output resolved each frame by SceneColorChain::resolve().
  // Matches base_hdr_color before the first resolve(); read-only for terminal
  // post-process passes and debug views.
  ImageId hdr_color {};
  ImageId main_depth {};
  ImageId msaa_color {};
  ImageId final_color {};

  PassId main_pass {};
  PassId main_phase2_pass {};
  PassId skybox_pass {};
};

} // namespace hierro
