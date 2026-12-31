#include "bindless.slang"
#include "hierro_scene_filter.slang"

struct GtaoUbo {
  float4x4 view;
  float4x4 proj;
  float4x4 inv_proj;
  float4 params0; // radius, intensity, power, bilateral_blur
  float4 params1; // slices, steps, frame, enabled
  float4 screen;  // inv_width, inv_height, near, far
};

struct Push {
  uint raw_tex;
  uint raw_samp;
  GtaoUbo* ubo;
};

[[vk::push_constant]]
Push push;

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const GtaoUbo ubo = *push.ubo;
  Texture2D<float4> raw = hierro_texture(push.raw_tex);
  SamplerState raw_sampler = hierro_sampler(push.raw_samp);
  const float4 center = raw.SampleLevel(raw_sampler, input.uv, 0.0);
  if (center.g <= 1e-5 || ubo.params0.w <= 0.5) {
    return float4(center.r, center.r, center.r, 1.0);
  }
  const float2 tap = ubo.screen.xy;
  float sum = 0.0;
  float weight_sum = 0.0;
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      const float2 uv = input.uv + float2(float(x), float(y)) * tap * 1.5;
      const float4 neighbor = raw.SampleLevel(raw_sampler, uv, 0.0);
      if (neighbor.g <= 1e-5) {
        continue;
      }
      const float depth_weight = bilateral_depth_weight(
        center.g,
        neighbor.g,
        ubo.params0.x * 0.1
      );
      const float spatial_weight = exp(-0.18 * float(x * x + y * y));
      const float weight = depth_weight * spatial_weight;
      sum += neighbor.r * weight;
      weight_sum += weight;
    }
  }
  const float filtered = weight_sum > 1e-5 ? sum / weight_sum : center.r;
  return float4(filtered, filtered, filtered, 1.0);
}
