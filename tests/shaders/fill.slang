// Compute smoke test: writes a position-derived pattern into a storage
// buffer addressed through push data (no descriptors involved — those
// arrive with storage images in Phase 2).
struct Push {
  uint* out_buf;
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
  push.out_buf[tid.y * push.dim.x + tid.x] = tid.y * 100000u + tid.x;
}
