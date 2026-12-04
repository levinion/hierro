#include "bindless.slang"

struct DenoiseUbo {
  float4x4 inv_view_proj;
  float4x4 prev_view_proj;
  float4 params0; // temporal_blend, history_valid, normal_available, mode
  float4 params1; // inv_full_width, inv_full_height, inv_half_width, inv_half_height
};

struct Push {
  uint raw_ssr_tex;
  uint raw_ssr_samp;
  uint raw_ssgi_tex;
  uint raw_ssgi_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  uint history_ssr_tex;
  uint history_ssr_samp;
  uint history_ssgi_tex;
  uint history_ssgi_samp;
  DenoiseUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

struct DenoiseOut {
  float4 ssr : SV_Target0;
  float4 ssgi : SV_Target1;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  o.uv = uv;
  return o;
}

float sample_depth(Texture2D<float4> depth_tex, SamplerState depth_samp, float2 uv) {
  return depth_tex.Sample(depth_samp, uv).r;
}

float3 reconstruct_world(uint2 pixel, float4x4 inv_view_proj, float2 uv, float depth) {
  const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
  const float4 world = mul(inv_view_proj, float4(ndc, depth, 1.0));
  return world.xyz / world.w;
}

[shader("fragment")]
DenoiseOut fragMain(VSOut input) : SV_Target {
  DenoiseOut output;
  const DenoiseUbo ubo = *push.ubo;
  Texture2D<float4> raw_ssr = hierro_texture(push.raw_ssr_tex);
  Texture2D<float4> raw_ssgi = hierro_texture(push.raw_ssgi_tex);
  SamplerState raw_ssr_sampler = hierro_sampler(push.raw_ssr_samp);
  SamplerState raw_ssgi_sampler = hierro_sampler(push.raw_ssgi_samp);
  if (ubo.params0.w > 0.5) {
    output.ssr = raw_ssr.Sample(raw_ssr_sampler, input.uv);
    output.ssgi = raw_ssgi.Sample(raw_ssgi_sampler, input.uv);
    return output;
  }

  // Half-resolution Hi-Z depth keeps the 3x3 spatial kernel cache-friendly.
  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  const float depth = sample_depth(depth_texture, depth_sampler, input.uv);
  if (depth >= 0.99999) {
    output.ssr = float4(0.0, 0.0, 0.0, 0.0);
    output.ssgi = float4(0.0, 0.0, 0.0, 0.0);
    return output;
  }
  float3 normal = float3(0.0, 1.0, 0.0);
  if (push.normal_tex != 0xffffffffu && ubo.params0.z > 0.5) {
    normal = normalize(
      hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv).xyz
    );
  }
  const float2 half_texel = ubo.params1.zw;
  const float2 tap_step = half_texel * 1.5;
  float3 sum_ssr = float3(0.0, 0.0, 0.0);
  float3 sum_ssgi = float3(0.0, 0.0, 0.0);
  float sum_ssr_a = 0.0;
  float sum_ssgi_a = 0.0;
  float3 min_ssr = float3(1e20, 1e20, 1e20);
  float3 max_ssr = float3(-1e20, -1e20, -1e20);
  float3 min_ssgi = float3(1e20, 1e20, 1e20);
  float3 max_ssgi = float3(-1e20, -1e20, -1e20);
  float weight_sum = 0.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      const float2 uv = input.uv + float2(x, y) * tap_step;
      const float neighbor_depth = sample_depth(depth_texture, depth_sampler, uv);
      if (
        abs(neighbor_depth - depth) > max(0.002, (1.0 - depth) * 0.15)
      ) {
        continue;
      }
      float weight = exp(-float(x * x + y * y) * 0.18);
      if (push.normal_tex != 0xffffffffu && ubo.params0.z > 0.5) {
        const float3 neighbor_normal = normalize(
          hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), uv).xyz
        );
        weight *= pow(saturate(dot(normal, neighbor_normal)), 8.0);
      }
      const float4 ssr_sample = raw_ssr.Sample(raw_ssr_sampler, uv);
      const float4 ssgi_sample = raw_ssgi.Sample(raw_ssgi_sampler, uv);
      const float3 ssr = ssr_sample.rgb;
      const float3 ssgi = ssgi_sample.rgb;
      min_ssr = min(min_ssr, ssr);
      max_ssr = max(max_ssr, ssr);
      min_ssgi = min(min_ssgi, ssgi);
      max_ssgi = max(max_ssgi, ssgi);
      sum_ssr += ssr * weight;
      sum_ssgi += ssgi * weight;
      sum_ssr_a += ssr_sample.a * weight;
      sum_ssgi_a += ssgi_sample.a * weight;
      weight_sum += weight;
    }
  }
  const float4 center_ssr = raw_ssr.Sample(raw_ssr_sampler, input.uv);
  const float4 center_ssgi = raw_ssgi.Sample(raw_ssgi_sampler, input.uv);
  float3 current_ssr = weight_sum > 1e-5 ? sum_ssr / weight_sum : center_ssr.rgb;
  float3 current_ssgi = weight_sum > 1e-5 ? sum_ssgi / weight_sum : center_ssgi.rgb;
  float current_ssr_a = weight_sum > 1e-5 ? sum_ssr_a / weight_sum : center_ssr.a;
  float current_ssgi_a = weight_sum > 1e-5 ? sum_ssgi_a / weight_sum : center_ssgi.a;
  output.ssr = float4(current_ssr, current_ssr_a);
  output.ssgi = float4(current_ssgi, current_ssgi_a);

  if (ubo.params0.y > 0.5 && depth < 0.99999) {
    const float3 world = reconstruct_world(
      uint2(input.pos.xy),
      ubo.inv_view_proj,
      input.uv,
      depth
    );
    const float4 previous = mul(ubo.prev_view_proj, float4(world, 1.0));
    if (previous.w > 0.0001) {
      const float2 previous_uv = previous.xy / previous.w * 0.5 + 0.5;
      if (
        previous_uv.x >= 0.0 && previous_uv.x <= 1.0
        && previous_uv.y >= 0.0 && previous_uv.y <= 1.0
      ) {
        const float4 history_ssr = hierro_texture(push.history_ssr_tex)
                                     .Sample(hierro_sampler(push.history_ssr_samp), previous_uv);
        const float4 history_ssgi = hierro_texture(push.history_ssgi_tex)
                                      .Sample(hierro_sampler(push.history_ssgi_samp), previous_uv);
        const float3 clipped_ssr = clamp(history_ssr.rgb, min_ssr, max_ssr);
        const float3 clipped_ssgi = clamp(history_ssgi.rgb, min_ssgi, max_ssgi);
        const float blend = saturate(ubo.params0.x);
        output.ssr = float4(
          lerp(clipped_ssr, current_ssr, blend),
          lerp(history_ssr.a, current_ssr_a, blend)
        );
        output.ssgi = float4(
          lerp(clipped_ssgi, current_ssgi, blend),
          lerp(history_ssgi.a, current_ssgi_a, blend)
        );
      }
    }
  }
  return output;
}
