#include "bindless.slang"
#include "hierro_scene_pbr.slang"

struct PointLightData {
  float4 position_range;
  float4 color_intensity;
};

struct DeferredLightingUbo {
  float4x4 inv_view_proj;
  float4x4 view;
  float4 camera_pos;
  float4 light_dir;
  float4 light_color;
  float4 clear_color;
  float4 sky_zenith;
  float4 sky_horizon;
  float4 ground_color;
  float4 sun_dir;
  float4 sun_color;
  float ibl_intensity;
  float shadow_bias;
  float shadow_texel;
  uint use_shadow;
  uint point_light_count;
  uint apply_tonemap;
  uint pad0;
  uint pad1;
  PointLightData point_lights[8];
  CascadeData cascades;
};

struct Push {
  uint albedo_tex;
  uint albedo_samp;
  uint normal_tex;
  uint normal_samp;
  uint emissive_tex;
  uint emissive_samp;
  uint depth_tex;
  uint depth_samp;
  uint shadow_tex;
  uint shadow_samp;
  DeferredLightingUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2.0 - 1.0, 1.0, 1.0);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  DeferredLightingUbo ubo = *push.ubo;
  const float4 albedo_metallic =
    hierro_texture(push.albedo_tex).Sample(hierro_sampler(push.albedo_samp), input.uv);
  const float4 normal_roughness =
    hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
  const float4 emissive_mask =
    hierro_texture(push.emissive_tex).Sample(hierro_sampler(push.emissive_samp), input.uv);
  if (emissive_mask.a < 0.5) {
    const float3 clear = ubo.apply_tonemap != 0u ? aces_filmic(ubo.clear_color.rgb)
                                                 : ubo.clear_color.rgb;
    return float4(clear, 1.0);
  }

  const float depth =
    hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), input.uv).r;
  const float2 ndc = float2(input.uv.x * 2.0 - 1.0, input.uv.y * 2.0 - 1.0);
  const float4 world =
    mul(ubo.inv_view_proj, float4(ndc, depth, 1.0));
  const float3 world_pos = world.xyz / world.w;

  const float3 albedo = albedo_metallic.rgb;
  const float metallic = albedo_metallic.a;
  const float roughness = clamp(normal_roughness.a, 0.04, 1.0);
  const float3 normal = normalize(normal_roughness.xyz);
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world_pos);
  const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

  const float3 directional_light_dir = normalize(-ubo.light_dir.xyz);
  const float visibility = cascaded_shadow_factor(
    ubo.cascades,
    ubo.view,
    world_pos,
    normal,
    directional_light_dir,
    ubo.shadow_bias
  );
  float3 direct = eval_pbr_light(
    albedo,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    directional_light_dir,
    ubo.light_color.rgb * visibility
  );

  for (uint i = 0u; i < ubo.point_light_count && i < 8u; ++i) {
    const float3 to_light = ubo.point_lights[i].position_range.xyz - world_pos;
    const float distance_to_light = length(to_light);
    const float range = ubo.point_lights[i].position_range.w;
    if (distance_to_light <= 0.0001 || range <= 0.0001) {
      continue;
    }
    const float3 light_dir = to_light / distance_to_light;
    const float attenuation = point_light_attenuation(distance_to_light, range);
    const float3 radiance =
      ubo.point_lights[i].color_intensity.rgb * ubo.point_lights[i].color_intensity.w
      * attenuation;
    direct += eval_pbr_light(
      albedo,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      light_dir,
      radiance
    );
  }

  const float3 ibl = environment_lighting(
    albedo,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    ubo.sky_zenith.rgb,
    ubo.sky_horizon.rgb,
    ubo.ground_color.rgb,
    ubo.sun_dir.xyz,
    ubo.sun_color.rgb,
    ubo.ibl_intensity
  );
  float3 hdr = ibl + direct + emissive_mask.rgb;
  if (ubo.cascades.debug != 0u && ubo.cascades.count > 0u) {
    hdr = lerp(
      hdr,
      cascade_debug_color(ubo.cascades, ubo.view, world_pos) * 0.6,
      0.15
    );
  }
  const float3 color = ubo.apply_tonemap != 0u ? aces_filmic(hdr) : hdr;
  return float4(color, 1.0);
}
