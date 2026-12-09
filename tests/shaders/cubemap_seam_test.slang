#include "bindless.slang"

struct CubemapSeamPush {
  uint cube_tex;
  uint cube_samp;
  uint output_image;
  uint pad0;
};

[[vk::push_constant]]
CubemapSeamPush push;

float3 seam_a(uint row) {
  const float d = 0.03;
  if (row == 0u) {
    return normalize(float3(1.0, 1.0 - d, 0.25));
  }
  if (row == 1u) {
    return normalize(float3(0.25, 1.0, 1.0 - d));
  }
  if (row == 2u) {
    return normalize(float3(1.0 - d, 0.25, 1.0));
  }
  return normalize(float3(-1.0, -1.0 + d, -0.25));
}

float3 seam_b(uint row) {
  const float d = 0.03;
  if (row == 0u) {
    return normalize(float3(1.0 - d, 1.0, 0.25));
  }
  if (row == 1u) {
    return normalize(float3(0.25, 1.0 - d, 1.0));
  }
  if (row == 2u) {
    return normalize(float3(1.0, 0.25, 1.0 - d));
  }
  return normalize(float3(-1.0 + d, -1.0, -0.25));
}

[numthreads(1, 1, 1)]
[shader("compute")]
void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  if (dispatch_id.y >= 4u || dispatch_id.x >= 2u) {
    return;
  }
  TextureCube<float4> cube = hierro_texture_cube(push.cube_tex);
  SamplerState sampler = hierro_sampler(push.cube_samp);
  const float3 direction = dispatch_id.x == 0u ? seam_a(dispatch_id.y) : seam_b(dispatch_id.y);
  hierro_storage_image(push.output_image)[dispatch_id.xy] =
    cube.SampleLevel(sampler, direction, 0.0);
}
