#include "bindless.slang"
#include "hierro_scene_sky.slang"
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
  float3 hdr = hierro_texture(push.scene_tex)
                 .Sample(hierro_sampler(push.scene_samp), uv)
                 .rgb;
  if (has_bloom) {
    const float3 bloom = hierro_texture(push.bloom_tex)
                           .Sample(hierro_sampler(push.bloom_samp), uv)
                           .rgb;
    hdr += bloom * bloom_intensity;
  }
  return hdr;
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
  return float4(color, 1.0);
}
