#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct DenoiseUbo {
  float4x4 inv_view_proj;
  float4x4 prev_view_proj;
  float4 params0; // temporal_blend, history_valid, normal_available, mode
  float4 params1; // inv_full_width, inv_full_height, inv_half_width, inv_half_height
};

struct Push {
  uint raw_tex;
  uint raw_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  uint history_tex;
  uint history_samp;
  DenoiseUbo* ubo;
};

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[[vk::push_constant]]
Push push;

float3 normalize_if_needed(float3 v) {
  const float len2 = dot(v, v);
  if (len2 > 0.999 && len2 < 1.001) {
    return v;
  }
  return normalize(v);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const DenoiseUbo ubo = *push.ubo;
  Texture2D<float4> raw = hierro_texture(push.raw_tex);
  SamplerState raw_sampler = hierro_sampler(push.raw_samp);
  if (ubo.params0.w > 0.5) {
    return raw.SampleLevel(raw_sampler, input.uv, 0.0);
  }

  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  const float depth = depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;
  if (depth >= 0.99999) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  const bool use_normal = push.normal_tex != 0xffffffffu && ubo.params0.z > 0.5;
  float3 normal = float3(0.0, 1.0, 0.0);
  if (use_normal) {
    normal = normalize_if_needed(
      hierro_texture(push.normal_tex)
        .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0).xyz
    );
  }
  const float4 center_raw = raw.SampleLevel(raw_sampler, input.uv, 0.0);
  const float3 center_rgb = all(isfinite(center_raw.rgb)) ? max(center_raw.rgb, 0.0) : float3(0.0);
  const float center_alpha = isfinite(center_raw.a) ? saturate(center_raw.a) : 0.0;
  const float2 tap_step = ubo.params1.zw * 1.5;
  const float axis_spatial_weight = exp(-0.18);
  const float center_luma = dot(center_rgb, float3(0.2126, 0.7152, 0.0722));
  // Karis luma weighting suppresses isolated HDR fireflies during spatial filtering.
  const float center_weight = 1.0 / (1.0 + center_luma);
  float3 sum = center_rgb * center_weight;
  float sum_alpha = center_alpha * center_weight;
  float3 mean = center_rgb;
  float3 mean_sq = center_rgb * center_rgb;
  float sample_count = 1.0;
  float weight_sum = center_weight;
  for (uint tap_index = 0u; tap_index < 4u; ++tap_index) {
    const int x = tap_index == 0u ? 1 : (tap_index == 1u ? -1 : 0);
    const int y = tap_index == 2u ? 1 : (tap_index == 3u ? -1 : 0);
    const float2 uv = input.uv + float2(x, y) * tap_step;
    const float neighbor_depth = depth_texture.SampleLevel(depth_sampler, uv, 0.0).r;
    if (abs(neighbor_depth - depth) > max(0.002, (1.0 - depth) * 0.15)) {
      continue;
    }
    float weight = axis_spatial_weight;
    if (use_normal) {
      const float3 neighbor_normal = normalize_if_needed(
        hierro_texture(push.normal_tex)
          .SampleLevel(hierro_sampler(push.normal_samp), uv, 0.0).xyz
      );
      float normal_weight = saturate(dot(normal, neighbor_normal));
      normal_weight *= normal_weight;
      normal_weight *= normal_weight;
      normal_weight *= normal_weight;
      weight *= normal_weight;
    }
    const float4 sample_raw = raw.SampleLevel(raw_sampler, uv, 0.0);
    const float3 sample_rgb = all(isfinite(sample_raw.rgb)) ? max(sample_raw.rgb, 0.0) : float3(0.0);
    const float sample_alpha = isfinite(sample_raw.a) ? saturate(sample_raw.a) : 0.0;
    const float sample_luma = dot(sample_rgb, float3(0.2126, 0.7152, 0.0722));
    weight /= (1.0 + sample_luma);
    mean += sample_rgb;
    mean_sq += sample_rgb * sample_rgb;
    sample_count += 1.0;
    sum += sample_rgb * weight;
    sum_alpha += sample_alpha * weight;
    weight_sum += weight;
  }
  const float3 avg = mean / sample_count;
  const float3 variance = max(mean_sq / sample_count - avg * avg, float3(0.0));
  const float3 stddev = sqrt(variance);
  const float3 minimum = max(avg - 1.5 * stddev, float3(0.0));
  const float3 maximum = avg + 1.5 * stddev;
  float3 current = weight_sum > 1e-5 ? sum / weight_sum : center_rgb;
  float current_alpha = weight_sum > 1e-5 ? sum_alpha / weight_sum : center_alpha;
  float4 output = float4(current, current_alpha);
  if (ubo.params0.y > 0.5 && depth < 0.99999) {
    const float3 world = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
    const float4 previous = mul(ubo.prev_view_proj, float4(world, 1.0));
    if (previous.w > 0.0001) {
      const float2 previous_uv = previous.xy / previous.w * 0.5 + 0.5;
      if (all(previous_uv >= 0.0) && all(previous_uv <= 1.0)) {
        const float4 history_raw = hierro_texture(push.history_tex)
                                     .SampleLevel(hierro_sampler(push.history_samp), previous_uv, 0.0);
        const float3 history_rgb = all(isfinite(history_raw.rgb))
          ? max(history_raw.rgb, 0.0)
          : current;
        const float history_alpha = isfinite(history_raw.a)
          ? saturate(history_raw.a)
          : current_alpha;
        const float blend = saturate(ubo.params0.x);
        output = float4(
          lerp(clamp(history_rgb, minimum, maximum), current, blend),
          lerp(history_alpha, current_alpha, blend)
        );
      }
    }
  }
  return output;
}
