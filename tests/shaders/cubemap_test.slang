#include "bindless.slang"

struct CubemapPush {
  uint cube_tex;
  uint cube_samp;
  uint output_image;
  uint pad0;
};

[[vk::push_constant]]
CubemapPush push;

float3 face_direction(uint face) {
  if (face == 0u) {
    return float3(1.0, 0.0, 0.0);
  }
  if (face == 1u) {
    return float3(-1.0, 0.0, 0.0);
  }
  if (face == 2u) {
    return float3(0.0, 1.0, 0.0);
  }
  if (face == 3u) {
    return float3(0.0, -1.0, 0.0);
  }
  if (face == 4u) {
    return float3(0.0, 0.0, 1.0);
  }
  return float3(0.0, 0.0, -1.0);
}

[numthreads(1, 1, 1)]
[shader("compute")]
void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  if (dispatch_id.x >= 6u || dispatch_id.y >= 2u) {
    return;
  }
  TextureCube<float4> cube = hierro_texture_cube(push.cube_tex);
  SamplerState sampler = hierro_sampler(push.cube_samp);
  const float4 color = cube.SampleLevel(
    sampler,
    face_direction(dispatch_id.x),
    float(dispatch_id.y)
  );
  hierro_storage_image(push.output_image)[dispatch_id.xy] = color;
}
