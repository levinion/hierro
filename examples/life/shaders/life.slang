// Conway's Game of Life, one generation per dispatch. State lives in R
// (0.0 dead / 1.0 alive); src is sampled (texel fetch, no sampler needed),
// dst is a UAV. init seeds a random soup so no CPU upload path is needed.
#include "bindless.slang"

struct Push {
  uint src_img;
  uint dst_img;
  uint2 dim;
  uint init;
  uint step;
  uint2 brush_pos;
  uint brush_active;
};

[[vk::push_constant]]
Push push;

uint hash(uint2 p) {
  uint h = p.x * 374761393u + p.y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= push.dim.x || tid.y >= push.dim.y) {
    return;
  }
  RWTexture2D<float4> dst =
    hierro_storage_image(push.dst_img);
  if (push.init != 0) {
    dst[tid.xy] =
      (hash(tid.xy) % 100u < 18u) ? float4(1, 1, 1, 1) : float4(0, 0, 0, 1);
    return;
  }
  if (push.brush_active != 0 && all(tid.xy == push.brush_pos)) {
    dst[tid.xy] = float4(1, 1, 1, 1);
    return;
  }
  if (push.step == 0) {
    return;
  }
  Texture2D<float4> src = hierro_texture(push.src_img);
  int w = int(push.dim.x);
  int h = int(push.dim.y);
  // Dead-border semantics: out-of-range neighbours count as dead.
  // (Clamping would duplicate edge texels into the neighbourhood and
  // corrupt the rule at the borders.)
  int n = 0;
  for (int dy = -1; dy <= 1; dy++) {
    for (int dx = -1; dx <= 1; dx++) {
      if (dx == 0 && dy == 0) {
        continue;
      }
      int2 p = int2(int(tid.x) + dx, int(tid.y) + dy);
      if (p.x < 0 || p.y < 0 || p.x >= w || p.y >= h) {
        continue;
      }
      n += int(src.Load(int3(p, 0)).r + 0.5);
    }
  }
  float alive = src.Load(int3(int2(tid.xy), 0)).r;
  float next = alive > 0.5 ? ((n == 2 || n == 3) ? 1.0 : 0.0)
                           : (n == 3 ? 1.0 : 0.0);
  dst[tid.xy] = float4(next, next, next, 1.0);
}
