#include "bindless.slang"

struct BlurPush {
  uint src_tex;
  uint src_samp;
  float2 texel_size;
  uint mode;
  uint pad0;
};

[[vk::push_constant]]
BlurPush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")] VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut output;
  output.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  output.uv = uv;
  return output;
}

  [shader("fragment")] float4 fragMain(VSOut input) :
  SV_Target {
  Texture2D<float4> source = hierro_texture(push.src_tex);
  SamplerState sampler = hierro_sampler(push.src_samp);
  const float2 uv = input.uv;
  float4 color = float4(0.0);
  if (push.mode == 0u) {
    const float2 offset = push.texel_size;
    color += source.SampleLevel(sampler, uv + float2(-offset.x, -offset.y), 0.0);
    color += source.SampleLevel(sampler, uv + float2(offset.x, -offset.y), 0.0);
    color += source.SampleLevel(sampler, uv + float2(-offset.x, offset.y), 0.0);
    color += source.SampleLevel(sampler, uv + float2(offset.x, offset.y), 0.0);
    color *= 0.25;
  } else {
    const float2 offset = push.texel_size * 1.5;
    color += source.SampleLevel(sampler, uv + float2(-offset.x, 0.0), 0.0) * 0.25;
    color += source.SampleLevel(sampler, uv + float2(offset.x, 0.0), 0.0) * 0.25;
    color += source.SampleLevel(sampler, uv + float2(0.0, -offset.y), 0.0) * 0.25;
    color += source.SampleLevel(sampler, uv + float2(0.0, offset.y), 0.0) * 0.25;
  }
  return color;
}
