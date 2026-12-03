#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
};

struct UniformBuffer {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
  float4 light_dir;
  float4 light_color;
};

struct Push {
  Vertex* verts;
  uint* indices;
  UniformBuffer* ubo;
  float4 base_color;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
};

[shader("vertex")]
VSOutput vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  UniformBuffer ubo = *push.ubo;
  VSOutput o;
  o.pos = mul(ubo.proj, mul(ubo.view, mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0))));
  return o;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  UniformBuffer ubo = *push.ubo;
  float3 normal = normalize(float3(0.0, 0.0, 1.0));
  float ndotl = max(dot(normal, normalize(-ubo.light_dir.xyz)), 0.0);
  float3 lit = push.base_color.rgb * (0.2 + 0.8 * ndotl) * ubo.light_color.rgb;
  return float4(lit, push.base_color.a);
}
