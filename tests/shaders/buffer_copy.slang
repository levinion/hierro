// Reads one storage buffer and writes src + 1 into another. Both addresses
// arrive through push constants so the test exercises RenderGraph buffer
// hazards rather than descriptor binding.
struct Push {
  uint* src;
  uint* dst;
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
  uint index = tid.y * push.dim.x + tid.x;
  push.dst[index] = push.src[index] + 1u;
}
