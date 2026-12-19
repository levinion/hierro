#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct TaaUbo {
  float4x4 inv_view_proj;
  float4x4 prev_view_proj;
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
      .Sample(hierro_sampler(push.current_samp), uv)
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

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  TaaUbo ubo = *push.ubo;
  const float3 current = sample_current(input.uv);
  if (ubo.params1.y > 0.5 || ubo.params0.w < 0.5 || ubo.params1.x < 0.5) {
    return float4(current, 1.0);
  }

  const float depth =
    hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), input.uv).r;
  if (depth >= 0.99999) {
    return float4(current, 1.0);
  }
  const float3 world_pos = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
  const float4 prev = mul(ubo.prev_view_proj, float4(world_pos, 1.0));
  if (prev.w <= 1e-5) {
    return float4(current, 1.0);
  }
  const float2 prev_uv = prev.xy / prev.w * 0.5 + 0.5;
  if (prev_uv.x < 0.0 || prev_uv.x > 1.0 || prev_uv.y < 0.0 || prev_uv.y > 1.0) {
    return float4(current, 1.0);
  }

  const float2 offset = float2(ubo.params1.z, ubo.params1.w);
  const float3 center_ycocg = rgb_to_ycocg(current);
  float3 min_color = center_ycocg;
  float3 max_color = center_ycocg;
  for (uint tap_index = 0u; tap_index < 4u; ++tap_index) {
    const int x = tap_index == 0u ? 1 : (tap_index == 1u ? -1 : 0);
    const int y = tap_index == 2u ? 1 : (tap_index == 3u ? -1 : 0);
    const float3 neighbor =
      rgb_to_ycocg(sample_current(input.uv + float2(x, y) * offset));
    min_color = min(min_color, neighbor);
    max_color = max(max_color, neighbor);
  }
  const float3 history_raw = hierro_texture(push.history_tex)
                               .Sample(hierro_sampler(push.history_samp), prev_uv)
                               .rgb;
  const float3 history = all(isfinite(history_raw)) ? max(history_raw, 0.0) : current;
  const float3 history_ycocg = clamp(rgb_to_ycocg(history), min_color, max_color);
  const float3 filtered = ycocg_to_rgb(history_ycocg);
  return float4(
    sanitize_color(lerp(filtered, current, saturate(ubo.params0.z))),
    1.0
  );
}
