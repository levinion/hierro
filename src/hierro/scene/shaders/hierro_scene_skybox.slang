#include "hierro_scene_sky.slang"

struct SkyUbo {
  float4x4 inv_view_proj;
  float4 camera_pos;
  float4 sky_zenith;
  float4 sky_horizon;
  float4 ground_color;
  float4 sun_dir;
  float4 sun_color;
};

struct Push {
  SkyUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOutput o;
  o.pos = float4(uv * 2.0 - 1.0, 1.0, 1.0);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  SkyUbo ubo = *push.ubo;
  const float2 ndc = float2(input.uv.x * 2.0 - 1.0, input.uv.y * 2.0 - 1.0);
  const float4 near_point = mul(ubo.inv_view_proj, float4(ndc, 0.0, 1.0));
  const float4 far_point = mul(ubo.inv_view_proj, float4(ndc, 1.0, 1.0));
  const float3 direction =
    normalize(far_point.xyz / far_point.w - near_point.xyz / near_point.w);

  const float3 color = sample_sky_radiance(
    direction,
    0.02,
    ubo.sky_zenith.rgb,
    ubo.sky_horizon.rgb,
    ubo.ground_color.rgb,
    ubo.sun_dir.xyz,
    ubo.sun_color.rgb
  );
  const float3 output = ubo.camera_pos.w > 0.5 ? aces_filmic(color) : color;
  return float4(output, 1.0);
}
