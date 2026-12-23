#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct CompositeUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 params0; // intensity, debug_only, 0, 0
  float4 params1; // normal_available, albedo_available, 0, 0
  float4 screen;
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint gi_tex;
  uint gi_samp;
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

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const CompositeUbo ubo = *push.ubo;
  const float3 scene = hierro_texture(push.color_tex)
                         .SampleLevel(hierro_sampler(push.color_samp), input.uv, 0.0).rgb;
  if (ubo.params1.z < 0.5) {
    return float4(scene, 1.0);
  }
  const float depth = hierro_texture(push.depth_tex)
                        .SampleLevel(hierro_sampler(push.depth_samp), input.uv, 0.0).r;
  if (depth >= 0.99999) {
    return float4(scene, 1.0);
  }
  float3 albedo = scene;
  float metallic = 0.0;
  if (push.albedo_tex != 0xffffffffu && ubo.params1.y > 0.5) {
    const float4 albedo_metallic = hierro_texture(push.albedo_tex)
                                     .SampleLevel(hierro_sampler(push.albedo_samp), input.uv, 0.0);
    albedo = albedo_metallic.rgb;
    metallic = albedo_metallic.a;
  }
  const float4 gi = hierro_texture(push.gi_tex)
                       .SampleLevel(hierro_sampler(push.gi_samp), input.uv, 0.0);
  const float3 raw_diffuse = gi.rgb * albedo * (1.0 - metallic) * ubo.params0.x;
  const float3 diffuse = all(isfinite(raw_diffuse)) ? max(raw_diffuse, 0.0) : float3(0.0);
  if (ubo.params0.y > 0.5) {
    return float4(diffuse, 1.0);
  }
  return float4(scene + diffuse, 1.0);
}
