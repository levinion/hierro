struct VSInput {
  float3 pos : POSITION;
  float3 color : COLOR;
  float2 uv : TEXCOORD0;
};

struct UniformBuffer {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
};

struct PushGBuffer {
  uint tex;
  uint samp;
  UniformBuffer* ubo;
};

[[vk::push_constant]]
PushGBuffer push;

struct VSOut {
  float4 pos : SV_Position;
  float3 color : COLOR;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(VSInput i) {
  VSOut o;
  UniformBuffer ub = *push.ubo;
  o.pos = mul(ub.proj, mul(ub.view, mul(ub.model, float4(i.pos, 1))));
  o.color = i.color;
  o.uv = i.uv;
  return o;
}

struct PSOut {
  float4 albedo : SV_Target0;
  float4 normal : SV_Target1;
};

[shader("fragment")]
PSOut fragMain(VSOut i) {
  Texture2D tex = (DescriptorHandle<Texture2D>)push.tex;
  SamplerState samp = (DescriptorHandle<SamplerState>)push.samp;
  float4 c = tex.Sample(samp, i.uv);
  PSOut o;
  o.albedo = c;
  o.normal = float4(i.color * 0.5 + 0.5, 1); // encode color as pseudo-normal
  return o;
}

