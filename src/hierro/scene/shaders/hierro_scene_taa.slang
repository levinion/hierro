#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct TaaUbo {
  float4x4 reproject;
  float4 params0; // x=jitter.x, y=jitter.y, z=blend, w=enabled
  float4 params1; // x=history_valid, y=mode
};

struct Push {
  uint current_tex;
  uint current_samp;
  uint depth_tex;
  uint depth_samp;
  uint history_tex;
  uint history_samp;
  TaaUbo* ubo;
};

float3 sanitize_color(float3 c) {
  return all(isfinite(c)) ? max(c, 0.0) : float3(0.0);
}

[[vk::push_constant]]
Push push;



[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

float3 sample_current(float2 uv) {
  return sanitize_color(
    hierro_texture(push.current_tex)
      .SampleLevel(hierro_sampler(push.current_samp), uv, 0.0)
      .rgb
  );
}

float3 rgb_to_ycocg(float3 color) {
  return float3(
    0.25 * color.r + 0.5 * color.g + 0.25 * color.b,
    0.5 * color.r - 0.5 * color.b,
    -0.25 * color.r + 0.5 * color.g - 0.25 * color.b
  );
}

float3 ycocg_to_rgb(float3 color) {
  return float3(
    color.x + color.y - color.z,
    color.x + color.z,
    color.x - color.y - color.z
  );
}

// Reversible Reinhard compression (Karis/UE/Bevy style) keeps HDR specular
// spikes from inflating neighborhood variance and causing firefly flicker.
float3 tonemap_reinhard(float3 c) {
  const float luma = max(dot(c, float3(0.2126, 0.7152, 0.0722)), 0.0);
  return c / (1.0 + luma);
}

float3 inverse_reinhard(float3 c) {
  const float luma = clamp(dot(c, float3(0.2126, 0.7152, 0.0722)), 0.0, 0.999);
  return c / max(1.0 - luma, 1e-4);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  TaaUbo ubo = *push.ubo;
  const float2 jitter_uv = ubo.params0.xy * 0.5;
  const float2 current_uv = clamp(
    input.uv + jitter_uv,
    float2(0.0, 0.0),
    float2(1.0, 1.0)
  );
  const float3 current = sample_current(current_uv);
  if (ubo.params1.y > 0.5 || ubo.params0.w < 0.5 || ubo.params1.x < 0.5) {
    return float4(current, 1.0);
  }

  const float depth = hierro_texture(push.depth_tex)
                        .SampleLevel(hierro_sampler(push.depth_samp), current_uv, 0.0).r;
  const float2 ndc = input.uv * 2.0 - 1.0;
  const float4 prev = mul(ubo.reproject, float4(ndc, depth <= 1e-5 ? 1e-5 : depth, 1.0));
  if (prev.w <= 1e-5) {
    return float4(current, 1.0);
  }
  const float2 prev_uv = prev.xy / prev.w * 0.5 + 0.5;
  if (prev_uv.x < 0.0 || prev_uv.x > 1.0 || prev_uv.y < 0.0 || prev_uv.y > 1.0) {
    return float4(current, 1.0);
  }

  const float2 offset = float2(ubo.params1.z, ubo.params1.w);
  const float3 current_tm = tonemap_reinhard(current);
  const float3 center_ycocg = rgb_to_ycocg(current_tm);
  float3 sum_color = center_ycocg;
  float3 sum_sq = center_ycocg * center_ycocg;
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      if (x == 0 && y == 0) {
        continue;
      }
      const float2 tap_uv = clamp(
        current_uv + float2(float(x), float(y)) * offset,
        float2(0.0, 0.0),
        float2(1.0, 1.0)
      );
      const float3 tap = rgb_to_ycocg(tonemap_reinhard(sample_current(tap_uv)));
      sum_color += tap;
      sum_sq += tap * tap;
    }
  }
  const float3 mean_color = sum_color / 9.0;
  const float3 mean_sq = sum_sq / 9.0;
  const float3 variance = max(
    mean_sq - mean_color * mean_color,
    float3(0.0, 0.0, 0.0)
  );
  const float3 stddev = sqrt(variance);
  const float3 min_color = mean_color - 1.25 * stddev;
  const float3 max_color = mean_color + 1.25 * stddev;
  const float3 history_raw = hierro_texture(push.history_tex)
                               .SampleLevel(hierro_sampler(push.history_samp), prev_uv, 0.0)
                               .rgb;
  const float3 history = all(isfinite(history_raw)) ? max(history_raw, 0.0) : current;
  const float3 history_ycocg = clamp(rgb_to_ycocg(tonemap_reinhard(history)), min_color, max_color);
  const float3 filtered_tm = max(ycocg_to_rgb(history_ycocg), float3(0.0));
  const float3 resolved_tm = lerp(filtered_tm, current_tm, saturate(ubo.params0.z));
  return float4(
    sanitize_color(inverse_reinhard(resolved_tm)),
    1.0
  );
}
