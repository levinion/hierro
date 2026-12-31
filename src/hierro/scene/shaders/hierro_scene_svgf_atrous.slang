#include "bindless.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_filter.slang"

struct SvgfAtrousUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 params0; // near_plane, far_plane, step_size, roughness_scale_enabled
  float4 params1; // sigma_depth, sigma_normal, sigma_luma, 0
  float4 screen;  // inv_pass_width, inv_pass_height, 0, 0
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint moments_tex;
  uint moments_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  SvgfAtrousUbo* ubo;
};

struct SvgfAtrousOut {
  float4 color : SV_Target0;
  float4 moments : SV_Target1;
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

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
SvgfAtrousOut fragMain(FullscreenVSOut input) {
  const SvgfAtrousUbo ubo = *push.ubo;
  Texture2D<float4> color_texture = hierro_texture(push.color_tex);
  SamplerState color_sampler = hierro_sampler(push.color_samp);
  Texture2D<float4> moments_texture = hierro_texture(push.moments_tex);
  SamplerState moments_sampler = hierro_sampler(push.moments_samp);
  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);

  const float4 center_color = color_texture.SampleLevel(color_sampler, input.uv, 0.0);
  const float4 center_moments = moments_texture.SampleLevel(moments_sampler, input.uv, 0.0);
  SvgfAtrousOut output;
  const float center_depth = depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;
  if (center_depth <= 1e-5) {
    output.color = center_color;
    output.moments = center_moments;
    return output;
  }

  const float near_plane = ubo.params0.x;
  const float far_plane = ubo.params0.y;
  const float2 texel = ubo.screen.xy;
  const bool has_normal = push.normal_tex != 0xffffffffu;
  const bool roughness_mode = ubo.params0.w > 0.5 && has_normal;
  float effective_step = max(1.0, ubo.params0.z);
  float sigma_l = ubo.params1.z;
  float3 center_normal;
  if (has_normal) {
    const float4 normal_roughness = hierro_texture(push.normal_tex)
                                      .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0);
    center_normal = unit_normal(normal_roughness.xyz, float3(0.0, 1.0, 0.0));
    if (roughness_mode) {
      const float roughness = clamp(normal_roughness.a, 0.04, 1.0);
      if (roughness < 0.06) {
        output.color = center_color;
        output.moments = center_moments;
        return output;
      }
      const float r_factor = smoothstep(0.06, 0.4, roughness);
      effective_step = max(1.0, round(ubo.params0.z * r_factor));
      sigma_l *= r_factor;
    }
  } else {
    center_normal = reconstruct_depth_normal(
      depth_texture,
      depth_sampler,
      ubo.inv_view_proj,
      input.uv,
      texel,
      ubo.camera_pos.xyz
    );
  }

  const float center_linear = linearize_depth(center_depth, near_plane, far_plane);
  const float center_luma = luminance(center_color.rgb);
  float filtered_var = 0.0;
  float var_weight_sum = 0.0;
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      const float2 uv = input.uv + float2(float(x), float(y)) * texel;
      const float w = float((x == 0 ? 2 : 1) * (y == 0 ? 2 : 1)) / 16.0;
      const float variance_sample = moments_texture.SampleLevel(moments_sampler, uv, 0.0).a;
      filtered_var += max(isfinite(variance_sample) ? variance_sample : 0.0, 0.0) * w;
      var_weight_sum += w;
    }
  }
  filtered_var /= max(var_weight_sum, 1e-5);

  float3 sum_color = float3(0.0, 0.0, 0.0);
  float sum_alpha = 0.0;
  float sum_weight = 0.0;
  float sum_weight_sq_variance = 0.0;
  [unroll]
  for (int y = -1; y <= 1; ++y) {
    [unroll]
    for (int x = -1; x <= 1; ++x) {
      const float2 uv = input.uv + float2(float(x), float(y)) * effective_step * texel;
      const float sample_depth = depth_texture.SampleLevel(depth_sampler, uv, 0.0).r;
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
        uv,
        texel,
        ubo.camera_pos.xyz
      );
      const float4 sample_color = color_texture.SampleLevel(color_sampler, uv, 0.0);
      const float4 sample_moments = moments_texture.SampleLevel(moments_sampler, uv, 0.0);
      const float3 sample_rgb =
        all(isfinite(sample_color.rgb)) ? max(sample_color.rgb, 0.0) : float3(0.0);
      const float sample_luma = luminance(sample_rgb);
      const float kernel_weight = float((x == 0 ? 2 : 1) * (y == 0 ? 2 : 1)) / 16.0;
      const float edge_weight = svgf_edge_weight(
        center_linear,
        sample_linear,
        center_normal,
        sample_normal,
        center_luma,
        sample_luma,
        ubo.params1.x,
        ubo.params1.y,
        sigma_l,
        filtered_var
      );
      const float weight = kernel_weight * edge_weight;
      sum_color += sample_rgb * weight;
      sum_alpha += saturate(isfinite(sample_color.a) ? sample_color.a : 0.0) * weight;
      sum_weight += weight;
      const float sample_variance = max(isfinite(sample_moments.a) ? sample_moments.a : 0.0, 0.0);
      sum_weight_sq_variance += weight * weight * sample_variance;
    }
  }

  if (sum_weight <= 1e-5) {
    output.color = center_color;
    output.moments = center_moments;
    return output;
  }
  const float var_out = sum_weight_sq_variance / max(sum_weight * sum_weight, 1e-8);
  output.color = float4(sum_color / sum_weight, sum_alpha / sum_weight);
  output.moments = float4(center_moments.rgb, var_out);
  return output;
}
