#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct GtaoUbo {
  float4x4 view;
  float4x4 proj;
  float4x4 inv_proj;
  float4 params0; // radius, intensity, power, falloff
  float4 params1; // slices, steps, frame, enabled
  float4 screen;  // inv_width, inv_height, near, far
};

struct Push {
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  uint hiz_tex;
  uint hiz_samp;
  GtaoUbo* ubo;
};

float3 safe_normalize(float3 v, float3 fallback) {
  const float len2 = dot(v, v);
  return (len2 > 1e-8 && isfinite(len2)) ? v / sqrt(len2) : fallback;
}

[[vk::push_constant]]
Push push;

float3 reconstruct_view(float4x4 inv_proj, float2 uv, float depth) {
  const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
  const float4 view = mul(inv_proj, float4(ndc, depth, 1.0));
  return view.xyz / view.w;
}

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const GtaoUbo ubo = *push.ubo;
  if (ubo.params1.w < 0.5) {
    return float4(1.0, 0.0, 0.0, 1.0);
  }
  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  const float depth =
    depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;
  if (depth <= 1e-5) {
    return float4(1.0, 0.0, 0.0, 1.0);
  }

  const float3 view_pos = reconstruct_view(ubo.inv_proj, input.uv, depth);
  // Clamp before storing into the R16G16F raw target to avoid fp16 +inf
  // (which would produce NaN depth weights in gtao_blur).
  const float center_linear = min(
    linearize_depth(depth, ubo.screen.z, ubo.screen.w),
    65000.0
  );
  const float3 normal = safe_normalize(
    hierro_texture(push.normal_tex)
      .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0).xyz,
    float3(0.0, 1.0, 0.0)
  );
  const float3 view_normal = safe_normalize(
    mul((float3x3)ubo.view, normal),
    float3(0.0, 0.0, 1.0)
  );
  const float3 tangent = safe_normalize(
    cross(
      view_normal,
      abs(view_normal.z) < 0.99 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0)
    ),
    float3(1.0, 0.0, 0.0)
  );
  const float3 bitangent = cross(view_normal, tangent);
  const uint slices = (uint)clamp(ubo.params1.x, 1.0, 4.0);
  const uint steps = (uint)clamp(ubo.params1.y, 2.0, 6.0);
  const float radius = max(ubo.params0.x, 0.01);
  // GTAO has no temporal accumulation pass; use a spatially-dithered,
  // frame-stable IGN rotation so stationary views do not crawl or flicker.
  const float noise = ign(input.pos.xy, 0.0) * (6.28318530718 / float(slices));
  float occlusion = 0.0;
  float weight_sum = 0.0;

  for (uint slice = 0u; slice < slices; ++slice) {
    const float phi = noise + (float(slice) + 0.5) * 6.28318530718 / float(slices);
    const float3 slice_direction = safe_normalize(
      tangent * cos(phi) + bitangent * sin(phi),
      tangent
    );
    for (uint step = 0u; step < steps; ++step) {
      const float fraction = (float(step) + 1.0) / float(steps);
      const float distance = radius * (0.15 + 0.85 * fraction * fraction);
      const float3 sample_view =
        view_pos + slice_direction * distance + view_normal * (radius * 0.02);
      const float4 clip = mul(ubo.proj, float4(sample_view, 1.0));
      if (clip.w <= 1e-5) {
        continue;
      }
      const float2 sample_uv = clip.xy / clip.w * 0.5 + 0.5;
      if (any(sample_uv < 0.0) || any(sample_uv > 1.0)) {
        continue;
      }
      float scene_depth;
      if (push.hiz_tex != 0xffffffffu) {
        // scene.hiz.0.g stores the 2x2 maximum depth (nearest surface under
        // Infinite Reversed-Z), sampled from the half-resolution Hi-Z target.
        scene_depth = hierro_texture(push.hiz_tex)
                        .SampleLevel(hierro_sampler(push.hiz_samp), sample_uv, 0.0).g;
      } else {
        scene_depth = depth_texture.SampleLevel(depth_sampler, sample_uv, 0.0).r;
      }
      if (scene_depth <= 1e-5) {
        continue;
      }
      const float3 scene_view = reconstruct_view(ubo.inv_proj, sample_uv, scene_depth);
      const float3 delta = scene_view - view_pos;
      const float delta_length = length(delta);
      if (delta_length <= 1e-4 || delta_length > radius * 1.75) {
        continue;
      }
      if (abs(scene_view.z - sample_view.z) > radius * 2.0) {
        continue;
      }
      const float inv_delta_length = 1.0 / delta_length;
      const float horizon_sin = saturate(dot(view_normal, delta * inv_delta_length));
      const float cosine_integral = horizon_sin * horizon_sin;
      const float distance_falloff =
        1.0 - smoothstep(radius * 0.35, radius * 1.75, delta_length);
      const float falloff = lerp(1.0, distance_falloff, ubo.params0.w);
      occlusion += cosine_integral * falloff;
      weight_sum += falloff;
    }
  }

  const float normalized_occlusion = occlusion / max(weight_sum, 1e-4);
  float ao = 1.0 - saturate(normalized_occlusion * max(ubo.params0.y, 0.0));
  ao = pow(saturate(ao), max(ubo.params0.z, 0.01));
  return float4(ao, center_linear, 0.0, 1.0);
}
