#include "bindless.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_ss_trace_common.slang"

struct SsrTraceUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4 camera_pos;
  float4 params0; // max_distance, thickness, max_roughness, frame
  float4 params1; // normal_available, max_steps, 0, 0
  float4 screen;  // inv_full_width, inv_full_height, near_plane, far_plane
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint depth_tex;
  uint depth_samp;
  uint hiz_tex;
  uint hiz_samp;
  uint normal_tex;
  uint normal_samp;
  SsrTraceUbo* ubo;
};

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[[vk::push_constant]]
Push push;

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const SsrTraceUbo ubo = *push.ubo;
  if (ubo.params1.z < 0.5) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  const float depth = hierro_texture(push.depth_tex)
                        .SampleLevel(hierro_sampler(push.depth_samp), input.uv, 0.0).r;
  if (depth <= 1e-5) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  float3 normal;
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.x > 0.5) {
    const float4 normal_roughness = hierro_texture(push.normal_tex)
                                      .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
    if (roughness > ubo.params0.z) {
      return float4(0.0, 0.0, 0.0, 0.0);
    }
    normal = normalize(normal_roughness.xyz);
  } else {
    normal = reconstruct_depth_normal(
      hierro_texture(push.depth_tex),
      hierro_sampler(push.depth_samp),
      ubo.inv_view_proj,
      input.uv,
      ubo.screen.xy,
      ubo.camera_pos.xyz
    );
  }
  const float3 world = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world);
  if (roughness > ubo.params0.z) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  // Keep IGN jitter temporally stable so 1-spp SSR does not shimmer on
  // stationary cameras.
  const float jitter = ign(input.pos.xy, 0.0);
  const float3 reflection = reflect(-view_dir, normal);
  const SsTraceHit hit = trace_screen_ray(
    world + normal * 0.02,
    reflection,
    jitter,
    ubo.view_proj,
    ubo.screen.z,
    ubo.screen.w,
    ubo.screen.xy,
    ubo.params0.x,
    ubo.params0.y,
    (uint)clamp(ubo.params1.y, 1.0, 48.0),
    hierro_texture(push.color_tex),
    hierro_sampler(push.color_samp),
    hierro_texture(push.hiz_tex),
    hierro_sampler(push.hiz_samp)
  );
  if (!hit.hit) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  const float2 edge = smoothstep(float2(0.0), float2(0.08), hit.uv)
    * smoothstep(float2(0.0), float2(0.08), 1.0 - hit.uv);
  const float max_roughness = max(ubo.params0.z, 0.05);
  const float roughness_fade =
    1.0 - smoothstep(max_roughness * 0.6, max_roughness, roughness);
  return float4(hit.color, edge.x * edge.y * roughness_fade);
}
