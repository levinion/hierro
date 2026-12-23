#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct CompositeUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 params0; // intensity, max_roughness, debug_only, 0
  float4 params1; // normal_available, albedo_available, 0, 0
  float4 screen;
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint reflection_tex;
  uint reflection_samp;
  uint depth_tex;
  uint depth_samp;
  uint albedo_tex;
  uint albedo_samp;
  uint normal_tex;
  uint normal_samp;
  CompositeUbo* ubo;
};

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[[vk::push_constant]]
Push push;

float3 fresnel_schlick_roughness(float3 f0, float roughness, float ndotv) {
  const float3 maximum = max(float3(1.0 - roughness), f0);
  const float f = 1.0 - ndotv;
  const float f2 = f * f;
  return f0 + (maximum - f0) * (f2 * f2 * f);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const CompositeUbo ubo = *push.ubo;
  const float3 scene = hierro_texture(push.color_tex)
                         .SampleLevel(hierro_sampler(push.color_samp), input.uv, 0.0).rgb;
  if (ubo.params1.z < 0.5) {
    return float4(scene, 1.0);
  }
  const float4 reflection = hierro_texture(push.reflection_tex)
                              .SampleLevel(hierro_sampler(push.reflection_samp), input.uv, 0.0);
  if (reflection.a <= 1e-4 && ubo.params0.z <= 0.5) {
    return float4(scene, 1.0);
  }
  const float depth = hierro_texture(push.depth_tex)
                        .SampleLevel(hierro_sampler(push.depth_samp), input.uv, 0.0).r;
  if (depth >= 0.99999) {
    return float4(scene, 1.0);
  }
  const float3 world = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
  float3 normal;
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.x > 0.5) {
    const float4 normal_roughness = hierro_texture(push.normal_tex)
                                      .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0);
    normal = normalize(normal_roughness.xyz);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
  } else {
    normal = reconstruct_depth_normal(
      hierro_texture(push.depth_tex),
      hierro_sampler(push.depth_samp),
      ubo.inv_view_proj,
      input.uv,
      ubo.screen.xy,
      ubo.camera_pos.xyz
    );
  }
  float3 albedo = scene;
  float metallic = 0.0;
  if (push.albedo_tex != 0xffffffffu && ubo.params1.y > 0.5) {
    const float4 albedo_metallic = hierro_texture(push.albedo_tex)
                                     .SampleLevel(hierro_sampler(push.albedo_samp), input.uv, 0.0);
    albedo = albedo_metallic.rgb;
    metallic = albedo_metallic.a;
  }
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world);
  const float ndotv = saturate(dot(normal, view_dir));
  const float3 f0 = lerp(float3(0.04), albedo, metallic);
  const float3 raw_specular = reflection.rgb
    * fresnel_schlick_roughness(f0, roughness, ndotv) * reflection.a * ubo.params0.x;
  const float3 specular = all(isfinite(raw_specular)) ? max(raw_specular, 0.0) : float3(0.0);
  if (ubo.params0.z > 0.5) {
    return float4(specular, 1.0);
  }
  return float4(scene + specular, 1.0);
}
