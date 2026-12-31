// Deterministic Life rules for tests: same update rule as
// render_graph life shader, plus init==2 which seeds a glider
// (init==1 keeps the random soup). A glider has period 4 and translates
// by (+1,+1), so exact pixel assertions are possible.
#include "bindless.slang"

struct Push {
  uint src_img;
  uint dst_img;
  uint2 dim;
  uint init;
  uint step;
};

[[vk::push_constant]]
Push push;

uint hash(uint2 p) {
  uint h = p.x * 374761393u + p.y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

// Pass the texture slot index rather than a Texture2D value: Slang debug
// info emits an invalid image-typed OpUndef for such parameters.
float life_next(uint src_idx, uint2 tid, uint2 dim) {
  int w = int(dim.x);
  int h = int(dim.y);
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
      n += int(hierro_texture(src_idx).Load(int3(p, 0)).r + 0.5);
    }
  }
  float alive = hierro_texture(src_idx).Load(int3(int2(tid), 0)).r;
  return alive > 0.5 ? ((n == 2 || n == 3) ? 1.0 : 0.0)
                     : (n == 3 ? 1.0 : 0.0);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= push.dim.x || tid.y >= push.dim.y) {
    return;
  }
  RWTexture2D<float4> dst =
    hierro_storage_image(push.dst_img);
  if (push.init == 2) {
    // Glider (period 4, translates (+1,+1) per period):
    //   .X.
    //   ..X
    //   XXX
    uint2 p = tid.xy;
    bool alive = (p.x == 1 && p.y == 0) || (p.x == 2 && p.y == 1)
      || (p.x <= 2 && p.y == 2);
    float v = alive ? 1.0 : 0.0;
    dst[tid.xy] = float4(v, v, v, 1.0);
    return;
  }
  if (push.init != 0) {
    dst[tid.xy] =
      (hash(tid.xy) % 100u < 18u) ? float4(1, 1, 1, 1) : float4(0, 0, 0, 1);
    return;
  }
  if (push.step == 0) {
    return;
  }
  float next = life_next(push.src_img, tid.xy, push.dim);
  dst[tid.xy] = float4(next, next, next, 1.0);
}
