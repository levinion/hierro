#pragma once

// Shared full-screen triangle and screen-space reconstruction helpers.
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
  return (near_plane * far_plane)
    / max(far_plane - depth * (far_plane - near_plane), 1e-5);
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
