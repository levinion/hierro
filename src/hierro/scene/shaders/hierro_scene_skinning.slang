#pragma once

struct SkinVertex {
  uint joints[4];
  float weights[4];
};

// Four-weight linear blend skinning in local mesh space. The helper is shared
// by G-buffer, forward/transparent and shadow vertex shaders. The UBO stores
// the two GpuAddress values as physical buffer pointers with an explicit
// validity flag, avoiding the Int64 shader capability.
float4x4 compute_skin_matrix(
  SkinVertex* skin_vertices,
  float4x4* joint_matrices,
  uint skinning_valid,
  uint vertex_index
) {
  if (skinning_valid == 0) {
    return float4x4(1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0);
  }
  const SkinVertex skin = skin_vertices[vertex_index];
  float4x4 result = float4x4(0.0);
  for (uint influence = 0; influence < 4; ++influence) {
    const float weight = skin.weights[influence];
    if (weight > 0.0) {
      result += joint_matrices[skin.joints[influence]] * weight;
    }
  }
  return result;
}
