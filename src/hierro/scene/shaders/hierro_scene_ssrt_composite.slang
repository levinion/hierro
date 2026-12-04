#include "bindless.slang"

struct CompositeUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 params0; // ssr_intensity, ssr_max_roughness, ssgi_intensity, debug_view
  float4 params1; // normal_available, albedo_available, 0, 0
  float4 screen;  // inv_full_width, inv_full_height, 0, 0
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint ssr_tex;
  uint ssr_samp;
  uint ssgi_tex;
  uint ssgi_samp;
  uint depth_tex;
  uint depth_samp;
  uint albedo_tex;
  uint albedo_samp;
  uint normal_tex;
  uint normal_samp;
  CompositeUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  o.uv = uv;
  return o;
}

float sample_depth(float2 uv) {
  return hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), uv).r;
}

float3 reconstruct_world(float2 uv, float depth) {
  const CompositeUbo ubo = *push.ubo;
  const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
  const float4 world = mul(ubo.inv_view_proj, float4(ndc, depth, 1.0));
  return world.xyz / world.w;
}

float3 depth_normal(float2 uv, float depth) {
  const CompositeUbo ubo = *push.ubo;
  const float2 texel = ubo.screen.xy;
  const float3 center = reconstruct_world(uv, depth);
  const float3 dx = reconstruct_world(uv + float2(texel.x, 0.0), sample_depth(uv + float2(texel.x, 0.0))) - center;
  const float3 dy = reconstruct_world(uv + float2(0.0, texel.y), sample_depth(uv + float2(0.0, texel.y))) - center;
  float3 normal = normalize(cross(dx, dy));
  if (dot(normal, ubo.camera_pos.xyz - center) < 0.0) {
    normal = -normal;
  }
  return normal;
}

float3 fresnel_schlick_roughness(float3 f0, float roughness, float ndotv) {
  const float3 max_reflection = max(float3(1.0 - roughness, 1.0 - roughness, 1.0 - roughness), f0);
  return f0 + (max_reflection - f0) * pow(1.0 - ndotv, 5.0);
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  const CompositeUbo ubo = *push.ubo;
  const float3 scene = hierro_texture(push.color_tex)
                         .Sample(hierro_sampler(push.color_samp), input.uv)
                         .rgb;
  const float depth = sample_depth(input.uv);
  if (depth >= 0.99999) {
    return float4(scene, 1.0);
  }
  const float3 world_pos = reconstruct_world(input.uv, depth);
  float3 normal = depth_normal(input.uv, depth);
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.x > 0.5) {
    const float4 normal_roughness =
      hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
    normal = normalize(normal_roughness.xyz);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
  }
  float3 albedo = scene;
  float metallic = 0.0;
  if (push.albedo_tex != 0xffffffffu && ubo.params1.y > 0.5) {
    const float4 albedo_metallic =
      hierro_texture(push.albedo_tex).Sample(hierro_sampler(push.albedo_samp), input.uv);
    albedo = albedo_metallic.rgb;
    metallic = albedo_metallic.a;
  }
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world_pos);
  const float ndotv = saturate(dot(normal, view_dir));
  const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
  const float4 ssr = hierro_texture(push.ssr_tex)
                       .Sample(hierro_sampler(push.ssr_samp), input.uv);
  const float4 ssgi = hierro_texture(push.ssgi_tex)
                        .Sample(hierro_sampler(push.ssgi_samp), input.uv);
  const float3 diffuse_gi =
    ssgi.rgb * albedo * (1.0 - metallic) * ubo.params0.z;
  const float3 specular_ssr = ssr.rgb * fresnel_schlick_roughness(f0, roughness, ndotv)
    * ssr.a * ubo.params0.x;
  const uint debug_view = (uint)ubo.params0.w;
  if (debug_view == 1u) {
    return float4(specular_ssr, 1.0);
  }
  if (debug_view == 2u) {
    return float4(diffuse_gi, 1.0);
  }
  return float4(scene + diffuse_gi + specular_ssr, 1.0);
}
