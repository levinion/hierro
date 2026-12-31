#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct BloomPush {
  uint src_tex;
  uint src_samp;
  uint aux_tex;
  uint aux_samp;
  uint mode;
  float inv_width;
  float inv_height;
  float threshold;
  float soft_knee;
  float pad0;
  float pad1;
  float pad2;
};

float3 sanitize_color(float3 c) {
  return all(isfinite(c)) ? max(c, 0.0) : float3(0.0);
}

[[vk::push_constant]]
BloomPush push;



[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

float3 sample_source(float2 uv, uint tex, uint sampler_index) {
  return sanitize_color(
    hierro_texture(tex).SampleLevel(hierro_sampler(sampler_index), uv, 0.0).rgb
  );
}

float3 sample_filtered(float2 uv, uint tex, uint sampler_index) {
  return hierro_texture(tex).SampleLevel(hierro_sampler(sampler_index), uv, 0.0).rgb;
}

float luminance(float3 color) {
  return dot(color, float3(0.2126, 0.7152, 0.0722));
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const float2 texel = float2(push.inv_width, push.inv_height);
  if (push.mode == 0u) {
    // Karis-weighted prefilter with a soft threshold knee.
    const float2 offsets[5] = {
      float2(-1.0, -1.0), float2(1.0, -1.0), float2(-1.0, 1.0),
      float2(1.0, 1.0), float2(0.0, 0.0)
    };
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight_sum = 0.0;
    for (int i = 0; i < 5; ++i) {
      const float3 sampled = max(
        sample_source(input.uv + offsets[i] * texel, push.src_tex, push.src_samp),
        float3(0.0, 0.0, 0.0)
      );
      const float weight = 1.0 / (1.0 + luminance(sampled));
      sum += sampled * weight;
      weight_sum += weight;
    }
    const float3 color = sum / max(weight_sum, 1e-5);
    const float brightness = max(color.r, max(color.g, color.b));
    const float knee = max(push.threshold * push.soft_knee, 1e-4);
    const float soft = clamp(brightness - push.threshold + knee, 0.0, 2.0 * knee);
    const float contribution = max(
      (soft * soft) / (4.0 * knee + 1e-4),
      brightness - push.threshold
    );
    const float factor = contribution / max(brightness, 1e-4);
    return float4(sanitize_color(color * max(factor, 0.0)), 1.0);
  }

  if (push.mode == 1u) {
    // 13-tap Jimenez-style downsample.
    const float3 c = sample_filtered(input.uv, push.src_tex, push.src_samp) * 0.125;
    const float3 n = sample_filtered(input.uv + float2(0.0, -2.0) * texel, push.src_tex, push.src_samp);
    const float3 s = sample_filtered(input.uv + float2(0.0, 2.0) * texel, push.src_tex, push.src_samp);
    const float3 e = sample_filtered(input.uv + float2(2.0, 0.0) * texel, push.src_tex, push.src_samp);
    const float3 w = sample_filtered(input.uv + float2(-2.0, 0.0) * texel, push.src_tex, push.src_samp);
    const float3 nw = sample_filtered(input.uv + float2(-1.0, -1.0) * texel, push.src_tex, push.src_samp);
    const float3 ne = sample_filtered(input.uv + float2(1.0, -1.0) * texel, push.src_tex, push.src_samp);
    const float3 sw = sample_filtered(input.uv + float2(-1.0, 1.0) * texel, push.src_tex, push.src_samp);
    const float3 se = sample_filtered(input.uv + float2(1.0, 1.0) * texel, push.src_tex, push.src_samp);
    const float3 nn = sample_filtered(input.uv + float2(0.0, -1.0) * texel, push.src_tex, push.src_samp);
    const float3 ss = sample_filtered(input.uv + float2(0.0, 1.0) * texel, push.src_tex, push.src_samp);
    const float3 ee = sample_filtered(input.uv + float2(1.0, 0.0) * texel, push.src_tex, push.src_samp);
    const float3 ww = sample_filtered(input.uv + float2(-1.0, 0.0) * texel, push.src_tex, push.src_samp);
    const float3 result = c + n * 0.0625 + s * 0.0625 + e * 0.0625 + w * 0.0625
      + (nw + ne + sw + se) * 0.125
      + (nn + ss + ee + ww) * 0.0625;
    return float4(sanitize_color(result), 1.0);
  }

  // 9-tap tent upsample, added to the same-resolution downsample.
  float3 sum = float3(0.0, 0.0, 0.0);
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      const float weight = (x == 0 && y == 0) ? 0.1875
        : (x == 0 || y == 0)              ? 0.09375
                                          : 0.0625;
      sum += sample_filtered(
        input.uv + float2(x, y) * texel,
        push.src_tex,
        push.src_samp
      ) * weight;
    }
  }
  const float3 base = sample_filtered(input.uv, push.aux_tex, push.aux_samp);
  return float4(sanitize_color(sum + base), 1.0);
}
