// Read a procedurally generated texture through a compute pass.
#include "bindless.slang"

struct Push {
  uint src_img;
  uint dst_img;
  uint2 dim;
};

[[vk::push_constant]]
Push push;

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= push.dim.x || tid.y >= push.dim.y) {
    return;
  }
  Texture2D<float4> src = hierro_texture(push.src_img);
  RWTexture2D<float4> dst = hierro_storage_image(push.dst_img);
  dst[tid.xy] = src.Load(int3(int2(tid.xy), 0));
}
