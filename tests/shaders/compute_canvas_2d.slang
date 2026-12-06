#include "bindless.slang"

struct Push {
  uint width;
  uint height;
  uint frame_index;
  uint ping_pong;
  uint read_tex;
  uint read_samp;
  uint write_storage;
  uint pad0;
  float time;
  float dt;
  float* user_ubo_address;
};

[[vk::push_constant]]
Push push;

[shader("compute")][numthreads(8, 8, 1)] void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= push.width || tid.y >= push.height) {
    return;
  }
  RWTexture2D<float4> output = hierro_storage_image(push.write_storage);
  const float value = float(push.frame_index) * 0.01;
  output[tid.xy] = float4(value, float(push.ping_pong), 0.5, 1.0);
}
