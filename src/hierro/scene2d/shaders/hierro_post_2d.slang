#include "bindless.slang"

struct Post2dPush {
  uint src_tex;
  uint src_samp;
  uint bloom_tex;
  uint bloom_samp;
  uint mode;
  uint enabled;
  uint bloom_enabled;
  uint pad0;
  float inv_width;
  float inv_height;
  float threshold;
  float intensity;
  float exposure;
  float pad1;
};

[[vk::push_constant]]
Post2dPush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")] VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut output;
  output.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  output.uv = uv;
  return output;
}

float3 sample_source(float2 uv, uint tex, uint sampler_index) {
  return hierro_texture(tex).Sample(hierro_sampler(sampler_index), uv).rgb;
}

float3 aces_filmic(float3 color) {
  const float a = 2.51;
  const float b = 0.03;
  const float c = 2.43;
  const float d = 0.59;
  const float e = 0.14;
  return saturate((color * (a * color + b)) / (color * (c * color + d) + e));
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  const float2 texel = float2(push.inv_width, push.inv_height);
  if (push.mode == 0u) {
    // Bright-pass prefilter sampled at half resolution.
    const float2 offsets[5] = { float2(-1.0, -1.0),
                                float2(1.0, -1.0),
                                float2(-1.0, 1.0),
                                float2(1.0, 1.0),
                                float2(0.0, 0.0) };
    float3 sum = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 5; ++i) {
      sum += max(sample_source(input.uv + offsets[i] * texel, push.src_tex, push.src_samp), 0.0);
    }
    const float3 color = sum / 5.0;
    const float brightness = max(color.r, max(color.g, color.b));
    const float knee = max(push.threshold * 0.5, 1e-4);
    const float soft = clamp(brightness - push.threshold + knee, 0.0, 2.0 * knee);
    const float contribution =
      max((soft * soft) / (4.0 * knee + 1e-4), brightness - push.threshold);
    return float4(color * max(contribution / max(brightness, 1e-4), 0.0), 1.0);
  }

  if (push.mode == 1u || push.mode == 2u) {
    // Separable 9-tap Gaussian at half resolution.
    const float2 axis = push.mode == 1u ? float2(1.0, 0.0) : float2(0.0, 1.0);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weight_sum = 0.0;
    for (int i = -4; i <= 4; ++i) {
      const float weight = exp(-0.5 * float(i * i) / 4.0);
      sum +=
        sample_source(input.uv + axis * texel * float(i), push.src_tex, push.src_samp) * weight;
      weight_sum += weight;
    }
    return float4(sum / max(weight_sum, 1e-5), 1.0);
  }

  const float3 scene = sample_source(input.uv, push.src_tex, push.src_samp);
  if (push.enabled == 0u) {
    return float4(saturate(scene), 1.0);
  }
  float3 hdr = scene * push.exposure;
  if (push.bloom_enabled != 0u) {
    hdr += sample_source(input.uv, push.bloom_tex, push.bloom_samp) * push.intensity;
  }
  return float4(aces_filmic(hdr), 1.0);
}
