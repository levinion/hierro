#include "bindless.slang"

struct PointLight {
  float4 position;
  float4 color;
};

struct LightUbo {
  PointLight lights[8];
  float4 camera_pos;
};

struct PushLight {
  uint albedo_tex;
  uint normal_tex;
  uint pos_tex;
  uint samp;
  LightUbo* ubo;
};

[[vk::push_constant]]
PushLight push;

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
float4 fragMain(VSOut input) : SV_Target {
  Texture2D<float4> albedo_tex = hierro_texture(push.albedo_tex);
  Texture2D<float4> normal_tex = hierro_texture(push.normal_tex);
  Texture2D<float4> position_tex = hierro_texture(push.pos_tex);
  SamplerState sampler = hierro_sampler(push.samp);
  float3 albedo = albedo_tex.Sample(sampler, input.uv).rgb;
  float3 raw_normal = normal_tex.Sample(sampler, input.uv).rgb;
  if (!(dot(raw_normal, raw_normal) > 1e-4)) {
    return float4(0.03, 0.04, 0.07, 1.0);
  }
  float3 normal = normalize(raw_normal);
  float3 world_pos = position_tex.Sample(sampler, input.uv).rgb;
  LightUbo lights = *push.ubo;
  float3 color = albedo * 0.035;
  const float PI = 3.14159265359;
  for (uint i = 0; i < 8; ++i) {
    float3 to_light = lights.lights[i].position.xyz - world_pos;
    float distance_sq = dot(to_light, to_light) + 0.0001;
    float3 light_dir = to_light * rsqrt(distance_sq);
    float ndotl = saturate(dot(normal, light_dir));
    float attenuation = 1.0 / (1.0 + 0.2 * distance_sq);
    color += albedo / PI * ndotl * lights.lights[i].color.rgb * attenuation;
  }
  color = color / (color + 1.0);
  return float4(color, 1.0);
}
