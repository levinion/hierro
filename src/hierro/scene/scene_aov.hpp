#pragma once

#include "hierro/render/rhi/resource_id.hpp"

namespace hierro {

// Declarative AOV capability request published by consumer plugins (for
// example a future denoiser). Producers read it during finish() or Startup and
// publish the targets they can provide without depending on the consumer.
struct SceneAovRequest {
  bool albedo = false;
  bool normal = false;
};

// Image targets published by a main renderer that supports the requested AOVs.
// Unsupported or unrequested fields stay invalid.
struct SceneAovTargets {
  ImageId albedo {};
  ImageId normal {};
};

} // namespace hierro
