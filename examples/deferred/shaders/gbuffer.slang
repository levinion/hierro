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
  float3 world_pos : TEXCOORD1;
  float3 normal : TEXCOORD2;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  UniformBuffer ubo = *push.ubo;
  float4 world = mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  VSOut o;
  o.pos = mul(ubo.proj, mul(ubo.view, world));
  o.uv = float2(v.uv[0], v.uv[1]);
  o.world_pos = world.xyz;
  o.normal = normalize(mul((float3x3)ubo.model, float3(v.normal[0], v.normal[1], v.normal[2])));
  return o;
}

struct GBufferOut {
  float4 albedo : SV_Target0;
  float4 normal : SV_Target1;
  float4 world_pos : SV_Target2;
};

[shader("fragment")]
GBufferOut fragMain(VSOut input) {
  Texture2D<float4> texture = hierro_texture(push.tex);
  SamplerState sampler = hierro_sampler(push.samp);
  GBufferOut o;
  o.albedo = texture.Sample(sampler, input.uv);
  o.normal = float4(normalize(input.normal), 1.0);
  o.world_pos = float4(input.world_pos, 1.0);
  return o;
}
