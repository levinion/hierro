#include "bindless.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_filter.slang"

struct SvgfTemporalUbo {
  float4x4 inv_view_proj;
  float4x4 prev_view_proj;
  float4 camera_pos;
  float4 params0; // near_plane, far_plane, history_valid, max_history
  float4 params1; // min_alpha, sigma_depth, sigma_normal, sigma_luma
  float4 screen;  // inv_pass_width, inv_pass_height, 0, 0
};

struct Push {
  uint raw_tex;
  uint raw_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  uint history_color_tex;
  uint history_color_samp;
  uint history_moments_tex;
  uint history_moments_samp;
  uint history_geo_tex;
  uint history_geo_samp;
  SvgfTemporalUbo* ubo;
};

struct SvgfTemporalOut {
  float4 color : SV_Target0;
  float4 moments : SV_Target1;
  float4 geo : SV_Target2;
};

[[vk::push_constant]]
Push push;

float3 sample_surface_normal(
  bool has_normal,
  uint normal_tex,
  uint normal_samp,
  Texture2D<float4> depth_texture,
  SamplerState depth_sampler,
  float4x4 inv_view_proj,
  float2 uv,
  float2 texel,
  float3 camera_pos
) {
  if (has_normal) {
    const float3 sampled =
      hierro_texture(normal_tex).SampleLevel(hierro_sampler(normal_samp), uv, 0.0).xyz;
    return unit_normal(sampled, float3(0.0, 1.0, 0.0));
  }
  return reconstruct_depth_normal(
    depth_texture,
    depth_sampler,
    inv_view_proj,
    uv,
    texel,
    camera_pos
  );
}

float3 clean_radiance(Texture2D<float4> texture, SamplerState sampler, float2 uv) {
  const float4 sample = texture.SampleLevel(sampler, uv, 0.0);
  return all(isfinite(sample.rgb)) ? max(sample.rgb, 0.0) : float3(0.0);
}

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
SvgfTemporalOut fragMain(FullscreenVSOut input) {
  const SvgfTemporalUbo ubo = *push.ubo;
  Texture2D<float4> raw_texture = hierro_texture(push.raw_tex);
  SamplerState raw_sampler = hierro_sampler(push.raw_samp);
  const float4 raw_sample = raw_texture.SampleLevel(raw_sampler, input.uv, 0.0);
  const float3 curr_color =
    all(isfinite(raw_sample.rgb)) ? max(raw_sample.rgb, 0.0) : float3(0.0);
  const float curr_alpha = isfinite(raw_sample.a) ? saturate(raw_sample.a) : 0.0;

  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  const float curr_depth = depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;

  SvgfTemporalOut output;
  if (curr_depth <= 1e-5) {
    output.color = float4(curr_color, curr_alpha);
    output.moments = float4(0.0, 0.0, 0.0, 0.0);
    output.geo = float4(0.0, 0.0, 0.0, 0.0);
    return output;
  }

  const float near_plane = ubo.params0.x;
  const float far_plane = ubo.params0.y;
  const float curr_linear = linearize_depth(curr_depth, near_plane, far_plane);
  const float2 texel = ubo.screen.xy;
  const bool has_normal = push.normal_tex != 0xffffffffu;
  const float3 curr_normal = sample_surface_normal(
    has_normal,
    push.normal_tex,
    push.normal_samp,
    depth_texture,
    depth_sampler,
    ubo.inv_view_proj,
    input.uv,
    texel,
    ubo.camera_pos.xyz
  );
  const float curr_luma = luminance(curr_color);

  float history_len = 1.0;
  float3 integrated_color = curr_color;
  float integrated_alpha = curr_alpha;
  float m1 = curr_luma;
  float m2 = curr_luma * curr_luma;

  if (ubo.params0.z > 0.5) {
    const float2 prev_uv = reproject_prev_uv(
      ubo.inv_view_proj,
      ubo.prev_view_proj,
      input.uv,
      curr_depth
    );
    if (all(prev_uv >= 0.0) && all(prev_uv <= 1.0)) {
      const float4 prev_geo = hierro_texture(push.history_geo_tex)
                                .SampleLevel(
                                  hierro_sampler(push.history_geo_samp),
                                  prev_uv,
                                  0.0
                                );
      const float3 prev_normal = unit_normal(prev_geo.rgb, float3(0.0, 1.0, 0.0));
      const float prev_linear = prev_geo.a;
      if (
        is_history_valid(
          prev_uv,
          curr_linear,
          prev_linear,
          curr_normal,
          prev_normal,
          0.1,
          0.85
        )
      ) {
        const float4 prev_color = hierro_texture(push.history_color_tex)
                                    .SampleLevel(
                                      hierro_sampler(push.history_color_samp),
                                      prev_uv,
                                      0.0
                                    );
        const float4 prev_moments = hierro_texture(push.history_moments_tex)
                                      .SampleLevel(
                                        hierro_sampler(push.history_moments_samp),
                                        prev_uv,
                                        0.0
                                      );
        if (all(isfinite(prev_color.rgb)) && isfinite(prev_color.a)) {
          const float prev_history = isfinite(prev_moments.b) ? max(prev_moments.b, 0.0) : 0.0;
          history_len = min(prev_history + 1.0, max(ubo.params0.w, 1.0));
          const float min_alpha = saturate(ubo.params1.x);
          const float alpha = max(min_alpha, 1.0 / max(history_len, 1.0));
          const float alpha_moments = max(0.2, 1.0 / max(history_len, 1.0));
          const float3 prev_rgb = max(prev_color.rgb, 0.0);
          const float prev_alpha = saturate(prev_color.a);
          integrated_color = lerp(prev_rgb, curr_color, alpha);
          integrated_alpha = lerp(prev_alpha, curr_alpha, alpha);
          const float prev_m1 = isfinite(prev_moments.r) ? prev_moments.r : curr_luma;
          const float prev_m2 =
            isfinite(prev_moments.g) ? max(prev_moments.g, 0.0) : curr_luma * curr_luma;
          m1 = lerp(prev_m1, curr_luma, alpha_moments);
          m2 = lerp(prev_m2, curr_luma * curr_luma, alpha_moments);
        }
      }
    }
  }

  float variance = 0.0;
  if (history_len >= 4.0) {
    variance = max(0.0, m2 - m1 * m1);
  } else {
    float sum_luma = 0.0;
    float sum_luma_sq = 0.0;
    float weight_sum = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y) {
      [unroll]
      for (int x = -1; x <= 1; ++x) {
        const float2 sample_uv = input.uv + float2(float(x), float(y)) * texel;
        const float sample_depth = depth_texture.SampleLevel(depth_sampler, sample_uv, 0.0).r;
        if (sample_depth <= 1e-5) {
          continue;
        }
        const float sample_linear = linearize_depth(sample_depth, near_plane, far_plane);
        const float3 sample_normal = sample_surface_normal(
          has_normal,
          push.normal_tex,
          push.normal_samp,
          depth_texture,
          depth_sampler,
          ubo.inv_view_proj,
          sample_uv,
          texel,
          ubo.camera_pos.xyz
        );
        const float3 sample_color = clean_radiance(raw_texture, raw_sampler, sample_uv);
        const float sample_luma = luminance(sample_color);
        const float depth_weight = bilateral_depth_weight(
          curr_linear,
          sample_linear,
          ubo.params1.y * max(curr_linear, 0.05)
        );
        const float normal_weight = bilateral_normal_weight(
          curr_normal,
          sample_normal,
          max(ubo.params1.z, 1.0)
        );
        const float weight = depth_weight * normal_weight * karis_weight(sample_color);
        sum_luma += sample_luma * weight;
        sum_luma_sq += sample_luma * sample_luma * weight;
        weight_sum += weight;
      }
    }
    if (weight_sum > 1e-5) {
      const float local_m1 = sum_luma / weight_sum;
      const float local_m2 = sum_luma_sq / weight_sum;
      variance = max(0.0, local_m2 - local_m1 * local_m1);
    }
  }

  output.color = float4(integrated_color, saturate(integrated_alpha));
  output.moments = float4(m1, m2, history_len, variance);
  output.geo = float4(curr_normal, min(curr_linear, 65000.0));
  return output;
}
