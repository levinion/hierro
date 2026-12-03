#pragma once

#include "bindless.slang"
#include "hierro_scene_sky.slang"

// Shared PBR primitives used by forward and deferred lighting.

float point_light_attenuation(float distance_to_light, float range) {
  if (distance_to_light <= 0.0001 || range <= 0.0001) {
    return 0.0;
  }
  const float ratio = saturate(distance_to_light / range);
  const float window = pow(saturate(1.0 - pow(ratio, 4.0)), 2.0);
  return window / (distance_to_light * distance_to_light + 0.01);
}

float3 eval_pbr_light(
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir,
  float3 light_dir,
  float3 radiance
) {
  const float PI = 3.14159265359;
  float ndotl = saturate(dot(normal, light_dir));
  if (ndotl <= 0.0) {
    return float3(0.0, 0.0, 0.0);
  }
  float3 half_dir = normalize(view_dir + light_dir + float3(1e-5, 0.0, 0.0));
  float ndotv = saturate(dot(normal, view_dir)) + 0.0001;
  float ndoth = saturate(dot(normal, half_dir));
  float hdotv = saturate(dot(half_dir, view_dir));

  float a = roughness * roughness;
  float a2 = a * a;
  float denominator = ndoth * ndoth * (a2 - 1.0) + 1.0;
  float distribution = a2 / (PI * denominator * denominator);
  float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
  float geometry =
    (ndotv / (ndotv * (1.0 - k) + k)) * (ndotl / (ndotl * (1.0 - k) + k));
  float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - hdotv, 5.0);
  float3 specular = (distribution * geometry * fresnel) / (4.0 * ndotv * ndotl + 0.0001);
  float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * albedo / PI;
  return (diffuse + specular) * radiance * ndotl;
}

float3 environment_lighting(
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir,
  float3 sky_zenith,
  float3 sky_horizon,
  float3 ground_color,
  float3 sun_dir,
  float3 sun_color,
  float ibl_intensity
) {
  const float3 reflected = reflect(-view_dir, normal);
  const float3 sky = sample_sky_radiance(
    reflected,
    roughness,
    sky_zenith,
    sky_horizon,
    ground_color,
    sun_dir,
    sun_color
  );
  const float ndotv = saturate(dot(normal, view_dir));
  const float3 specular = sky * env_brdf_approx(f0, roughness, ndotv);
  const float3 irradiance = environment_irradiance(normal, sky_zenith, sky_horizon, ground_color);
  const float3 diffuse = irradiance * albedo * (1.0 - metallic);
  return (diffuse + specular) * ibl_intensity;
}

float shadow_factor(
  float3 world_pos,
  float3 normal,
  float3 light_dir,
  float4x4 light_view_proj,
  float shadow_bias,
  float shadow_texel,
  uint use_shadow,
  uint shadow_tex,
  uint shadow_samp
) {
  if (use_shadow == 0u) {
    return 1.0;
  }
  const float3 biased_pos = world_pos + normal * (shadow_texel * 3.0);
  const float slope_bias = max(
    shadow_bias * (1.0 - saturate(dot(normal, light_dir))),
    shadow_bias * 0.25
  );
  const float4 light_space = mul(light_view_proj, float4(biased_pos, 1.0));
  const float3 projected = light_space.xyz / light_space.w;
  if (
    projected.z < 0.0 || projected.z > 1.0
    || abs(projected.x) > 1.0 || abs(projected.y) > 1.0
  ) {
    return 1.0;
  }

  const float2 uv = float2(projected.x * 0.5 + 0.5, projected.y * 0.5 + 0.5);
  Texture2D<float4> shadow_map = hierro_texture(shadow_tex);
  SamplerState shadow_sampler = hierro_sampler(shadow_samp);
  float visibility = 0.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      const float2 offset = float2(x, y) * shadow_texel * 1.5;
      const float depth = shadow_map.Sample(shadow_sampler, uv + offset).r;
      visibility += (projected.z - slope_bias > depth) ? 0.0 : 1.0;
    }
  }
  const float edge = max(abs(projected.x), abs(projected.y));
  const float fade = smoothstep(0.85, 1.0, edge);
  return lerp(visibility / 9.0, 1.0, fade);
}
