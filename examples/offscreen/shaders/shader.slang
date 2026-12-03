#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct UniformBuffer {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
};

struct Push {
  Vertex* verts;
  uint* indices;
  UniformBuffer* ubo;
  uint tex;
  uint samp;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float3 color;
  float2 tex_coord;
};

[shader("vertex")]
VSOutput vertMain(uint vid : SV_VertexID) {
  uint idx = push.indices[vid];
  Vertex v = push.verts[idx];
  float3 p = float3(v.pos[0], v.pos[1], v.pos[2]);
  float3 c = float3(v.color[0], v.color[1], v.color[2]);
  float2 uv = float2(v.uv[0], v.uv[1]);
  UniformBuffer ubo = *push.ubo;
  VSOutput o;
  o.pos = mul(ubo.proj, mul(ubo.view, mul(ubo.model, float4(p, 1.0))));
  o.color = c;
  o.tex_coord = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  Texture2D<float4> tex = hierro_texture(push.tex);
  SamplerState samp = hierro_sampler(push.samp);
  return tex.Sample(samp, input.tex_coord);
}
