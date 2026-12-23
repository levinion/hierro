#pragma once

#include "hierro_scene_screen.slang"

struct SsTraceHit {
  float3 color;
  float2 uv;
  bool hit;
};

// Shared screen-space ray march over the half-resolution Hi-Z level 0.
// Hardware depth is intentionally not sampled in the loop; thickness is in
// world-space metres and only the final hit is shaded.
SsTraceHit trace_screen_ray(
  float3 origin,
  float3 direction,
  float jitter,
  float4x4 view_proj,
  float near_plane,
  float far_plane,
  float2 inv_screen,
  float max_distance,
  float thickness,
  uint steps,
  Texture2D<float4> color_tex,
  SamplerState color_sampler,
  Texture2D<float4> hiz_tex,
  SamplerState hiz_sampler
) {
  SsTraceHit result = { float3(0.0), float2(0.0), false };
  const float epsilon = 0.0001;
  const float4 start_clip = mul(view_proj, float4(origin, 1.0));
  if (start_clip.w <= epsilon) {
    return result;
  }
  float end_t = max_distance;
  float4 end_clip = mul(view_proj, float4(origin + direction * max_distance, 1.0));
  if (end_clip.w <= epsilon) {
    const float fraction = clamp(
      (start_clip.w - epsilon) / max(start_clip.w - end_clip.w, 1e-5),
      0.0,
      1.0
    );
    end_t *= fraction;
    end_clip = mul(view_proj, float4(origin + direction * end_t, 1.0));
  }
  if (end_clip.w <= epsilon) {
    return result;
  }

  const float2 start_uv = start_clip.xy / start_clip.w * 0.5 + 0.5;
  float2 end_uv = end_clip.xy / end_clip.w * 0.5 + 0.5;
  if (any(start_uv < 0.0) || any(start_uv > 1.0)) {
    return result;
  }
  const float start_z = start_clip.z / start_clip.w;
  float end_z = end_clip.z / end_clip.w;
  const float2 delta = end_uv - start_uv;
  float fraction = 1.0;
  if (abs(delta.x) > 1e-6) {
    fraction = min(fraction, ((delta.x > 0.0 ? 1.0 : 0.0) - start_uv.x) / delta.x);
  }
  if (abs(delta.y) > 1e-6) {
    fraction = min(fraction, ((delta.y > 0.0 ? 1.0 : 0.0) - start_uv.y) / delta.y);
  }
  fraction = clamp(fraction, 0.0, 1.0);
  end_uv = start_uv + delta * fraction;
  end_z = lerp(start_z, end_z, fraction);

  float previous_t = 0.0;
  float hit_t = 0.0;
  bool found = false;
  float previous_ray = linearize_depth(start_z, near_plane, far_plane);
  float previous_scene = previous_ray;
  for (uint i = 0u; i < steps; ++i) {
    const float t = clamp((float(i) + 0.5 + jitter) / float(max(steps, 1u)), 0.0, 0.9999);
    const float2 uv = lerp(start_uv, end_uv, t);
    if (any(uv < 0.0) || any(uv > 1.0)) {
      break;
    }
    const float scene_depth = hiz_tex.SampleLevel(hiz_sampler, uv, 0.0).r;
    const float ray_depth = lerp(start_z, end_z, t);
    const float linear_ray = linearize_depth(ray_depth, near_plane, far_plane);
    if (scene_depth >= 0.99999) {
      previous_t = t;
      previous_ray = linear_ray;
      previous_scene = far_plane;
      continue;
    }
    const float linear_scene = linearize_depth(scene_depth, near_plane, far_plane);
    const bool crossed = previous_ray <= previous_scene && linear_ray > linear_scene;
    if (linear_ray > linear_scene && (linear_ray - linear_scene < thickness || crossed)) {
      found = true;
      hit_t = t;
      break;
    }
    previous_t = t;
    previous_ray = linear_ray;
    previous_scene = linear_scene;
  }
  if (!found) {
    return result;
  }

  float low = previous_t;
  float high = hit_t;
  for (int refine = 0; refine < 3; ++refine) {
    const float middle = (low + high) * 0.5;
    const float2 uv = lerp(start_uv, end_uv, middle);
    const float scene_depth = hiz_tex.SampleLevel(hiz_sampler, uv, 0.0).r;
    if (scene_depth >= 0.99999) {
      low = middle;
      continue;
    }
    const float ray_depth = lerp(start_z, end_z, middle);
    if (linearize_depth(ray_depth, near_plane, far_plane)
      > linearize_depth(scene_depth, near_plane, far_plane)) {
      high = middle;
    } else {
      low = middle;
    }
  }
  const float2 hit_uv = lerp(start_uv, end_uv, high);
  if (any(hit_uv < 0.0) || any(hit_uv > 1.0)) {
    return result;
  }
  const float3 raw_color = color_tex.SampleLevel(color_sampler, hit_uv, 0.0).rgb;
  // Clamp extreme HDR spikes before temporal accumulation to prevent fireflies.
  const float3 safe_color = all(isfinite(raw_color)) ? max(raw_color, 0.0) : float3(0.0);
  const float luma = dot(safe_color, float3(0.2126, 0.7152, 0.0722));
  const float max_luma = 8.0;
  result.color = luma > max_luma ? safe_color * (max_luma / luma) : safe_color;
  result.uv = hit_uv;
  result.hit = true;
  return result;
}
