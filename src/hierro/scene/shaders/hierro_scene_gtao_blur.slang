#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct GtaoUbo {
  float4x4 view;
  float4x4 proj;
  float4x4 inv_view;
  float4x4 view_proj;
  float4x4 inv_view_proj;
  float4 params0; // radius, intensity, power, bilateral_blur
  float4 params1; // slices, steps, frame, enabled
  float4 screen;  // inv_width, inv_height, near, far
};

struct Push {
  uint raw_tex;
  uint raw_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  GtaoUbo* ubo;
};

float3 safe_normalize(float3 v, float3 fallback) {
  const float len2 = dot(v, v);
  return (len2 > 1e-8 && isfinite(len2)) ? v / sqrt(len2) : fallback;
}

float3 unit_normal(float3 v, float3 fallback) {
  const float len2 = dot(v, v);
  if (len2 > 0.999 && len2 < 1.001) {
    return v;
  }
  return safe_normalize(v, fallback);
}

[[vk::push_constant]]
Push push;

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const GtaoUbo ubo = *push.ubo;
  Texture2D<float4> raw = hierro_texture(push.raw_tex);
  SamplerState raw_sampler = hierro_sampler(push.raw_samp);
  const float4 center = raw.SampleLevel(raw_sampler, input.uv, 0.0);
  if (ubo.params0.w <= 0.5) {
    return float4(center.r, center.r, center.r, 1.0);
  }

  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  Texture2D<float4> normal_texture = hierro_texture(push.normal_tex);
  SamplerState normal_sampler = hierro_sampler(push.normal_samp);
  const float center_depth = depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;
  if (center_depth >= 0.99999) {
    return float4(center.r, center.r, center.r, 1.0);
  }
  const float center_linear =
    linearize_depth(center_depth, ubo.screen.z, ubo.screen.w);
  const float3 center_normal = unit_normal(
    normal_texture.SampleLevel(normal_sampler, input.uv, 0.0).xyz,
    float3(0.0, 1.0, 0.0)
  );
  const float2 tap = ubo.screen.xy * 1.5;
  const float axis_spatial_weight = exp(-0.35);
  float sum = center.r;
  float weight_sum = 1.0;
  for (uint tap_index = 0u; tap_index < 4u; ++tap_index) {
    const int x = tap_index == 0u ? 1 : (tap_index == 1u ? -1 : 0);
    const int y = tap_index == 2u ? 1 : (tap_index == 3u ? -1 : 0);
    const float2 uv = input.uv + float2(x, y) * tap;
    const float neighbor_depth = depth_texture.SampleLevel(depth_sampler, uv, 0.0).r;
    if (neighbor_depth >= 0.99999) {
      continue;
    }
    const float neighbor_linear =
      linearize_depth(neighbor_depth, ubo.screen.z, ubo.screen.w);
    const float depth_weight =
      exp(-abs(neighbor_linear - center_linear) / max(ubo.params0.x * 0.1, 1e-4));
    const float3 neighbor_normal = unit_normal(
      normal_texture.SampleLevel(normal_sampler, uv, 0.0).xyz,
      float3(0.0, 1.0, 0.0)
    );
    float normal_weight = saturate(dot(center_normal, neighbor_normal));
    normal_weight *= normal_weight;
    normal_weight *= normal_weight;
    normal_weight *= normal_weight;
    const float weight = depth_weight * normal_weight * axis_spatial_weight;
    sum += raw.SampleLevel(raw_sampler, uv, 0.0).r * weight;
    weight_sum += weight;
  }
  const float filtered = weight_sum > 1e-5 ? sum / weight_sum : center.r;
  return float4(filtered, filtered, filtered, 1.0);
}
