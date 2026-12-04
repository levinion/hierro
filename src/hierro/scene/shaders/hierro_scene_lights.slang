#pragma once

// Shared CPU/GPU local-light layout. Must match hierro::LocalLightData and
// hierro::FrameClusteredLights in the C++ headers.
struct LocalLightData {
  float4 position_range; // xyz = world pos, w = range
  float4 color_intensity; // rgb = linear color, w = intensity
  float4 direction_inner; // xyz = spot direction, w = cos(inner)
  float4 type_outer_pad; // x = 0 point / 1 spot, y = cos(outer), zw = 0
};

struct ClusterGrid {
  uint offset;
  uint count;
};

static const uint kClusterGridX = 16u;
static const uint kClusterGridY = 9u;
static const uint kClusterGridZ = 24u;
static const uint kClusterMaxLights = 32u;
