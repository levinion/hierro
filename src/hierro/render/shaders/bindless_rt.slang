#pragma once

// Acceleration-structure access is opt-in. Keep this separate from bindless.slang
// so ordinary shaders never acquire the SPIR-V ray-query capability.
#include "bindless.slang"

[[vk::binding(3, 0)]] RaytracingAccelerationStructure hierro_tlas_table[];

RaytracingAccelerationStructure hierro_tlas(uint idx) {
  return hierro_tlas_table[NonUniformResourceIndex(idx)];
}
