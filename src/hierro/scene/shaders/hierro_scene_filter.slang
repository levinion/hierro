#pragma once

#include "hierro_scene_screen.slang"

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

float luminance(float3 c) {
  return dot(c, float3(0.2126, 0.7152, 0.0722));
}

float karis_weight(float3 c) {
  return 1.0 / (1.0 + max(luminance(c), 0.0));
}

float bilateral_depth_weight(float center_linear, float sample_linear, float sigma_depth) {
  return exp(-abs(sample_linear - center_linear) / max(sigma_depth, 1e-4));
}

float bilateral_normal_weight(float3 center_normal, float3 sample_normal, float power) {
  return pow(saturate(dot(center_normal, sample_normal)), power);
}

float svgf_edge_weight(
  float center_linear,
  float sample_linear,
  float3 center_normal,
  float3 sample_normal,
  float center_luma,
  float sample_luma,
  float sigma_z,
  float sigma_n,
  float sigma_l,
  float filtered_variance
) {
  const float depth_term =
    exp(-abs(center_linear - sample_linear) / max(sigma_z * max(center_linear, 0.05), 1e-4));
  const float normal_term = pow(saturate(dot(center_normal, sample_normal)), sigma_n);
  const float luma_term = exp(
    -abs(center_luma - sample_luma) / (sigma_l * sqrt(max(filtered_variance, 0.0)) + 1e-4)
  );
  return depth_term * normal_term * luma_term;
}

float2 reproject_prev_uv(
  float4x4 inv_view_proj,
  float4x4 prev_view_proj,
  float2 uv,
  float depth
) {
  const float3 world = reconstruct_world(inv_view_proj, uv, depth);
  const float4 prev_clip = mul(prev_view_proj, float4(world, 1.0));
  if (prev_clip.w <= 1e-5) {
    return float2(-1.0, -1.0);
  }
  const float2 prev_ndc = prev_clip.xy / prev_clip.w;
  return prev_ndc * 0.5 + 0.5;
}

float2 reproject_prev_uv_matrix(float4x4 reproject, float2 uv, float depth) {
  const float2 ndc = uv * 2.0 - 1.0;
  const float4 prev_clip = mul(reproject, float4(ndc, depth, 1.0));
  if (prev_clip.w <= 1e-5) {
    return float2(-1.0, -1.0);
  }
  const float2 prev_ndc = prev_clip.xy / prev_clip.w;
  return prev_ndc * 0.5 + 0.5;
}

bool is_history_valid(
  float2 prev_uv,
  float curr_linear,
  float prev_linear,
  float3 curr_normal,
  float3 prev_normal,
  float rel_depth_threshold,
  float normal_dot_threshold
) {
  if (!all(prev_uv >= 0.0) || !all(prev_uv <= 1.0)) {
    return false;
  }
  if (prev_linear <= 1e-4) {
    return false;
  }
  const float relative_depth = abs(curr_linear - prev_linear) / max(curr_linear, 0.1);
  if (relative_depth > rel_depth_threshold) {
    return false;
  }
  return dot(curr_normal, prev_normal) >= normal_dot_threshold;
}
