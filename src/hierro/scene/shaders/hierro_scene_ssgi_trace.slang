#include "bindless.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_ss_trace_common.slang"

struct SsgiTraceUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4 camera_pos;
  float4 params0; // max_distance, thickness, frame, normal_available
  float4 params1; // max_steps, 0, 0, 0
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
  SsgiTraceUbo* ubo;
};

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[[vk::push_constant]]
Push push;

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const SsgiTraceUbo ubo = *push.ubo;
  if (ubo.params1.y < 0.5) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  const float depth = hierro_texture(push.depth_tex)
                        .SampleLevel(hierro_sampler(push.depth_samp), input.uv, 0.0).r;
  if (depth >= 0.99999) {
    return float4(0.0, 0.0, 0.0, 0.0);
  }
  const float3 world = reconstruct_world(ubo.inv_view_proj, input.uv, depth);
  float3 normal;
  if (push.normal_tex != 0xffffffffu && ubo.params0.w > 0.5) {
    normal = normalize(
      hierro_texture(push.normal_tex)
        .SampleLevel(hierro_sampler(push.normal_samp), input.uv, 0.0).xyz
    );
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
  // Keep IGN sampling temporally stable so 1-spp SSGI does not flicker on
  // stationary cameras.
  const float random = ign(input.pos.xy, 0.0);
  const float angle = random * 6.28318530718;
  const float radial = sqrt(random);
  const float z = sqrt(max(1.0 - random, 0.0));
  const float3 basis = abs(normal.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
  const float3 tangent = normalize(cross(basis, normal));
  const float3 bitangent = cross(normal, tangent);
  const float3 direction = normalize(
    normal * z + tangent * cos(angle) * radial + bitangent * sin(angle) * radial
  );
  const SsTraceHit hit = trace_screen_ray(
    world + normal * 0.02,
    direction,
    random,
    ubo.view_proj,
    ubo.screen.z,
    ubo.screen.w,
    ubo.screen.xy,
    ubo.params0.x,
    ubo.params0.y,
    (uint)clamp(ubo.params1.x, 1.0, 48.0),
    hierro_texture(push.color_tex),
    hierro_sampler(push.color_samp),
    hierro_texture(push.hiz_tex),
    hierro_sampler(push.hiz_samp)
  );
  return hit.hit ? float4(hit.color, 1.0) : float4(0.0, 0.0, 0.0, 0.0);
}
