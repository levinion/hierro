#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
};

struct SceneUbo {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
  float4 base_color;
  float4 light_dir;
  float4 light_color;
  uint has_albedo;
  uint albedo_tex;
  uint albedo_samp;
  uint padding;
};

struct Push {
  Vertex* verts;
  uint* indices;
  SceneUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float3 world_pos : TEXCOORD1;
};

[shader("vertex")]
VSOutput vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  SceneUbo ubo = *push.ubo;
  float4 world = mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  VSOutput o;
  o.pos = mul(ubo.proj, mul(ubo.view, world));
  o.uv = float2(v.uv[0], v.uv[1]);
  o.world_pos = world.xyz;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  SceneUbo ubo = *push.ubo;
  float4 albedo = ubo.base_color;
  if (ubo.has_albedo != 0u) {
    Texture2D<float4> texture = hierro_texture(ubo.albedo_tex);
    SamplerState sampler = hierro_sampler(ubo.albedo_samp);
    albedo *= texture.Sample(sampler, input.uv);
  }

  float3 normal = normalize(cross(ddy(input.world_pos), ddx(input.world_pos)));
  float3 light_dir = normalize(-ubo.light_dir.xyz);
  float ndotl = abs(dot(normal, light_dir));
  float3 light = ubo.light_color.rgb * (0.2 + 0.8 * ndotl);
  return float4(albedo.rgb * light, albedo.a);
}
