struct PushLight {
  uint tex;
  uint samp;
};

[[vk::push_constant]]
PushLight push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid: SV_VertexID) {
  VSOut o;
  float2 uv = float2((vid << 1) & 2, vid & 2);
  o.pos = float4(uv * 2 - 1, 0, 1);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut i) : SV_Target {
  Texture2D tex = (DescriptorHandle<Texture2D>)push.tex;
  SamplerState samp = (DescriptorHandle<SamplerState>)push.samp;
  return tex.Sample(samp, i.uv);
}
