#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
};

struct UniformBuffer {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
};

struct PushGBuffer {
  Vertex* verts;
  uint* indices;
  UniformBuffer* ubo;
  uint tex;
  uint samp;
};

[[vk::push_constant]]
PushGBuffer push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  uint idx = push.indices[vid];
  Vertex v = push.verts[idx];
  float3 p = float3(v.pos[0], v.pos[1], v.pos[2]);
  float2 uv = float2(v.uv[0], v.uv[1]);
  UniformBuffer ub = *push.ubo;
  VSOut o;
  o.pos = mul(ub.proj, mul(ub.view, mul(ub.model, float4(p, 1))));
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut i) : SV_Target {
  Texture2D<float4> tex = hierro_texture(push.tex);
  SamplerState samp = hierro_sampler(push.samp);
  return tex.Sample(samp, i.uv);
}
