// Fullscreen present for the Life state: alive cells warm white,
// dead cells deep blue-black.
struct Push {
  uint tex;
  uint samp;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  VSOut o;
  float2 uv = float2((vid << 1) & 2, vid & 2);
  o.pos = float4(uv * 2 - 1, 0, 1);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut i) : SV_Target {
  Texture2D<float4> state = (DescriptorHandle<Texture2D<float4>>)push.tex;
  SamplerState samp = (DescriptorHandle<SamplerState>)push.samp;
  float v = state.Sample(samp, i.uv).r;
  float3 c = lerp(float3(0.02, 0.03, 0.08), float3(0.9, 1.0, 0.95), v);
  return float4(c, 1.0);
}
