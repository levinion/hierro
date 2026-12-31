#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct TonemapPush {
  uint scene_tex;
  uint scene_samp;
  uint bloom_tex;
  uint bloom_samp;
  float exposure;
  float bloom_intensity;
  float has_bloom;
  float radial_blur_strength;
  float radial_center_x;
  float radial_center_y;
  float vignette_strength;
  float vignette_softness;
  float vignette_r;
  float vignette_g;
  float vignette_b;
  float pad0;
};

[[vk::push_constant]]
TonemapPush push;



[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

float3 sample_hdr(float2 uv, bool has_bloom, float bloom_intensity) {
  float3 raw_hdr = hierro_texture(push.scene_tex)
                     .SampleLevel(hierro_sampler(push.scene_samp), uv, 0.0)
                     .rgb;
  float3 hdr = all(isfinite(raw_hdr)) ? max(raw_hdr, 0.0) : float3(0.0);
  if (has_bloom) {
    const float3 raw_bloom = hierro_texture(push.bloom_tex)
                               .SampleLevel(hierro_sampler(push.bloom_samp), uv, 0.0)
                               .rgb;
    const float3 bloom = all(isfinite(raw_bloom)) ? max(raw_bloom, 0.0) : float3(0.0);
    hdr += bloom * bloom_intensity;
  }
  return hdr;
}

float tonemap_ign(float2 pixel) {
  return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const bool has_bloom = push.has_bloom > 0.5;
  float3 hdr = sample_hdr(input.uv, has_bloom, push.bloom_intensity);

  if (push.radial_blur_strength > 0.001) {
    const float2 center = float2(push.radial_center_x, push.radial_center_y);
    const float2 direction = radial_blur_direction(input.uv, center);
    const float edge = radial_blur_edge(input.uv, center);
    const float amount = push.radial_blur_strength * edge * 0.045;
    float3 sum = hdr;
    float weight_sum = 1.0;
    [unroll]
    for (int i = 1; i < 8; ++i) {
      const float t = float(i) / 7.0;
      const float weight = 1.0 - t * 0.55;
      sum += sample_hdr(
        saturate(input.uv + direction * amount * t),
        has_bloom,
        push.bloom_intensity
      ) * weight;
      weight_sum += weight;
    }
    hdr = sum / max(weight_sum, 1e-5);
  }

  float3 color = aces_filmic(hdr * push.exposure);
  if (push.vignette_strength > 0.001) {
    const float mask = vignette_mask(input.uv, push.vignette_softness)
      * saturate(push.vignette_strength);
    color = lerp(color, float3(push.vignette_r, push.vignette_g, push.vignette_b), mask);
  }
  // Subtle triangular/IGN dither reduces banding in dark gradients (UE/Bevy style).
  const float dither = (tonemap_ign(input.pos.xy) - 0.5) / 255.0;
  return float4(saturate(color + dither), 1.0);
}
