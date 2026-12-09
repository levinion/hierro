#include "hierro_scene_screen.slang"

struct SkyUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 background_color;
};

struct Push {
  SkyUbo* ubo;
};

[[vk::push_constant]]
Push push;

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  FullscreenVSOut out = fullscreen_triangle(vid);
  out.pos.z = 1.0;
  return out;
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  SkyUbo ubo = *push.ubo;
  (void)input;
  const float3 color = ubo.background_color.rgb;
  const float3 output = ubo.camera_pos.w > 0.5 ? aces_filmic(color) : color;
  return float4(output, 1.0);
}
