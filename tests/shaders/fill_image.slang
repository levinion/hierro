// Compute storage-image smoke test: writes an exact-value pattern
// (0.0/1.0 only, so UNORM rounding can't blur the verification) into a
// UAV bound through the descriptor heap — the screen-space write path.
#include "bindless.slang"

struct Push {
  uint out_img;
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
  RWTexture2D<float4> out_tex =
    hierro_storage_image(push.out_img);
  float c = (((tid.x + tid.y) & 1u) != 0u) ? 1.0 : 0.0;
  out_tex[tid.xy] = float4(c, 1.0 - c, 1.0, 1.0);
}
