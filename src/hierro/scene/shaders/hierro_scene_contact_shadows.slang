#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct ContactShadowsUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4x4 view;
  float4 camera_pos;
  float4 light_dir; // xyz = direction toward light, w = max distance
  float4 params0;   // thickness, normal_bias, intensity, edge_fade
  float4 params1;   // max_steps, frame, enabled, debug_view
  float4 screen;    // inv_width, inv_height, near, far
};

struct Push {
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  ContactShadowsUbo* ubo;
};

float3 safe_normalize(float3 v, float3 fallback) {
  const float len2 = dot(v, v);
  return (len2 > 1e-8 && isfinite(len2)) ? v / sqrt(len2) : fallback;
}

[[vk::push_constant]]
Push push;

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const ContactShadowsUbo ubo = *push.ubo;
  if (ubo.params1.z < 0.5) {
    return float4(1.0, 1.0, 1.0, 1.0);
  }
  Texture2D<float4> depth_texture = hierro_texture(push.depth_tex);
  SamplerState depth_sampler = hierro_sampler(push.depth_samp);
  const float depth = depth_texture.SampleLevel(depth_sampler, input.uv, 0.0).r;
  if (depth <= 1e-5) {
    return float4(1.0, 1.0, 1.0, 1.0);
  }
  const float3 normal = safe_normalize(
    hierro_texture(push.normal_tex)
      .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0).xyz,
    float3(0.0, 1.0, 0.0)
  );
  const float3 light_direction = safe_normalize(
    ubo.light_dir.xyz,
    float3(0.0, 1.0, 0.0)
  );
  const float ndotl = dot(normal, light_direction);
  if (ndotl <= 0.0) {
    return float4(1.0, 1.0, 1.0, 1.0);
  }

  const float3 world = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
  const float3 origin =
    world + normal * max(ubo.params0.y, 0.001) + light_direction * max(ubo.params0.y, 0.001);
  // Contact shadows have no temporal accumulation pass; keep IGN jitter
  // frame-stable so edges do not flicker when the camera is stationary.
  const float jitter = ign(input.pos.xy, 0.0);
  const uint steps = (uint)clamp(ubo.params1.x, 16.0, 64.0);
  const float max_distance = max(ubo.light_dir.w, 0.01);
  const float4 clip_start = mul(ubo.view_proj, float4(origin, 1.0));
  const float4 clip_end =
    mul(ubo.view_proj, float4(origin + light_direction * max_distance, 1.0));
  float visibility = 1.0;
  float hit_distance = 0.0;
  bool hit = false;
  float previous_ray_linear = -1.0;
  float previous_scene_linear = -1.0;
  for (uint i = 0u; i < steps; ++i) {
    const float frac = (float(i) + 0.5 + jitter) / float(steps);
    const float t = frac * max_distance;
    const float4 clip = lerp(clip_start, clip_end, frac);
    if (clip.w <= 1e-5) {
      continue;
    }
    const float2 sample_uv = clip.xy / clip.w * 0.5 + 0.5;
    if (any(sample_uv < 0.0) || any(sample_uv > 1.0)) {
      break;
    }
    const float scene_depth =
      depth_texture.SampleLevel(depth_sampler, sample_uv, 0.0).r;
    if (scene_depth <= 1e-5) {
      previous_ray_linear = -1.0;
      previous_scene_linear = -1.0;
      continue;
    }
    const float ray_depth = clip.z / clip.w;
    const float ray_linear = linearize_depth(ray_depth, ubo.screen.z, ubo.screen.w);
    const float scene_linear =
      linearize_depth(scene_depth, ubo.screen.z, ubo.screen.w);
    const float delta = ray_linear - scene_linear;
    const bool crossed = i > 0u && previous_ray_linear > previous_scene_linear
      && ray_linear <= scene_linear;
    const bool in_thickness = delta > 0.0 && delta < ubo.params0.x;
    if (in_thickness || (crossed && abs(delta) < ubo.params0.x * 2.0)) {
      hit = true;
      hit_distance = t;
      break;
    }
    previous_ray_linear = ray_linear;
    previous_scene_linear = scene_linear;
  }

  if (hit) {
    const float distance_fade = 1.0 - smoothstep(max_distance * 0.55, max_distance, hit_distance);
    visibility = saturate(1.0 - distance_fade);
    const float edge = min(min(input.uv.x, 1.0 - input.uv.x), min(input.uv.y, 1.0 - input.uv.y));
    const float edge_fade = smoothstep(0.0, max(ubo.params0.w, 1e-4), edge);
    visibility = lerp(1.0, visibility, edge_fade);
  }

  if (ubo.params1.w > 0.5) {
    return float4(visibility, visibility, visibility, 1.0);
  }
  const float shadowed = lerp(1.0, visibility, saturate(ubo.params0.z));
  return float4(shadowed, shadowed, shadowed, 1.0);
}
