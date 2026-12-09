#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct SkyUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 background_color;
  uint env_cubemap_tex;
  uint env_cubemap_sampler;
  float env_intensity;
  float pad0;
  float4 env_rotation;
};

struct Push {
  SkyUbo* ubo;
};

[[vk::push_constant]]
Push push;

float3 rotate_sky_y(float3 direction, float4 rotation) {
  const float c = rotation.x;
  const float s = rotation.y;
  return float3(c * direction.x + s * direction.z, direction.y, -s * direction.x + c * direction.z);
}

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  FullscreenVSOut out = fullscreen_triangle(vid);
  out.pos.z = 1.0;
  return out;
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  SkyUbo ubo = *push.ubo;
  float3 color = ubo.background_color.rgb;
  if (ubo.env_cubemap_tex != 0xffffffffu) {
    const float3 near_world = reconstruct_world(ubo.inv_view_proj, input.uv, 0.0);
    const float3 far_world = reconstruct_world(ubo.inv_view_proj, input.uv, 1.0);
    const float3 direction = rotate_sky_y(normalize(far_world - near_world), ubo.env_rotation);
    color = hierro_texture_cube(ubo.env_cubemap_tex)
              .SampleLevel(hierro_sampler(ubo.env_cubemap_sampler), direction, 0.0)
              .rgb
      * ubo.env_intensity;
  }
  const float3 output = ubo.camera_pos.w > 0.5 ? aces_filmic(color) : color;
  return float4(output, 1.0);
}
