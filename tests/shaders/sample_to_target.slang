// Fullscreen triangle sampling a bindless Texture2D into the active target.
#include "bindless.slang"

struct SamplePush {
  uint src_image;
  uint src_sampler;
};

[[vk::push_constant]]
SamplePush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2u, vid & 2u);
  VSOut out;
  out.pos = float4(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0, 0.0, 1.0);
  out.uv = uv;
  return out;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  Texture2D<float4> tex = hierro_texture(push.src_image);
  SamplerState samp = hierro_sampler(push.src_sampler);
  return tex.Sample(samp, input.uv);
}
