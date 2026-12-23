#pragma once

// Shared full-screen triangle, tone mapping and screen-space reconstruction helpers.
float3 aces_filmic(float3 color) {
  color = max(color, float3(0.0, 0.0, 0.0));
  color *= 0.6;
  return (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);
}

struct FullscreenVSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

FullscreenVSOut fullscreen_triangle(uint vid) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  FullscreenVSOut out;
  out.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  out.uv = uv;
  return out;
}

float3 reconstruct_world(float4x4 inv_view_proj, float2 uv, float depth) {
  const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
  const float4 world = mul(inv_view_proj, float4(ndc, depth, 1.0));
  return world.xyz / world.w;
}

float linearize_depth(float depth, float near_plane, float far_plane) {
  (void)far_plane;
  // Infinite Reversed-Z: depth = near_plane / (-view_z)
  return near_plane / max(depth, 1e-6);
}

float3 reconstruct_depth_normal(
  Texture2D<float4> depth_tex,
  SamplerState depth_sampler,
  float4x4 inv_view_proj,
  float2 uv,
  float2 texel,
  float3 camera_pos
) {
  const float center_depth = depth_tex.SampleLevel(depth_sampler, uv, 0.0).r;
  const float3 center = reconstruct_world(inv_view_proj, uv, center_depth);
  const float3 dx = reconstruct_world(
    inv_view_proj,
    uv + float2(texel.x, 0.0),
    depth_tex.SampleLevel(depth_sampler, uv + float2(texel.x, 0.0), 0.0).r
  ) - center;
  const float3 dy = reconstruct_world(
    inv_view_proj,
    uv + float2(0.0, texel.y),
    depth_tex.SampleLevel(depth_sampler, uv + float2(0.0, texel.y), 0.0).r
  ) - center;
  float3 normal = normalize(cross(dx, dy));
  if (dot(normal, camera_pos - center) < 0.0) {
    normal = -normal;
  }
  return normal;
}

float ign(float2 pixel, float frame) {
  return frac(
    52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y + frame * 0.61803398875)
  );
}

// Radial blur direction and edge weight. The blur is strongest near the
// screen edge and fades to zero at the configured center.
float2 radial_blur_direction(float2 uv, float2 center) {
  const float2 delta = center - uv;
  const float distance = length(delta);
  return distance > 1e-5 ? delta / distance : float2(0.0, 0.0);
}

float radial_blur_edge(float2 uv, float2 center) {
  return smoothstep(0.08, 0.65, length(uv - center));
}

// Smooth post-tonemap vignette mask in [0, 1]. softness widens the falloff.
float vignette_mask(float2 uv, float softness) {
  const float2 centered = (uv - 0.5) * 2.0;
  const float distance = length(centered);
  const float soft = clamp(softness, 0.01, 1.0);
  return smoothstep(1.0 - soft, 1.0, distance);
}
