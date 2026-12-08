#pragma once

#include "bindless.slang"
#include "hierro_scene_sky.slang"
#include "hierro_scene_lights.slang"

// Shared PBR primitives used by forward and deferred lighting.

struct CascadeData {
  float4x4 view_proj[4];
  float splits[4];
  float texel_scale[4];
  float inv_resolution[4];
  uint shadow_tex[4];
  uint shadow_samp[4];
  uint count;
  float blend;
  uint debug;
};

float sample_cascade_pcf(
  CascadeData cascades,
  uint cascade,
  float3 world_pos,
  float3 normal,
  float3 light_dir,
  float shadow_bias
) {
  const float3 biased_pos =
    world_pos + normal * (shadow_bias * cascades.texel_scale[cascade] * 48.0);
  const float slope_bias = max(
    shadow_bias * cascades.texel_scale[cascade] * (1.0 - saturate(dot(normal, light_dir))),
    shadow_bias * cascades.texel_scale[cascade] * 0.25
  );
  const float4 light_space = mul(cascades.view_proj[cascade], float4(biased_pos, 1.0));
  const float3 projected = light_space.xyz / light_space.w;
  const float edge = max(abs(projected.x), abs(projected.y));
  if (projected.z < 0.0 || projected.z > 1.0 || edge > 1.0) {
    return 1.0;
  }
  const float2 uv = float2(projected.x * 0.5 + 0.5, projected.y * 0.5 + 0.5);
  Texture2D<float4> shadow_map = hierro_texture(cascades.shadow_tex[cascade]);
  SamplerState shadow_sampler = hierro_sampler(cascades.shadow_samp[cascade]);
  float visibility = 0.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      const float2 offset = float2(x, y) * cascades.inv_resolution[cascade] * 1.5;
      const float depth = shadow_map.Sample(shadow_sampler, uv + offset).r;
      visibility += (projected.z - slope_bias > depth) ? 0.0 : 1.0;
    }
  }
  const float fade = smoothstep(0.85, 1.0, edge);
  return lerp(visibility / 9.0, 1.0, fade);
}

uint cascade_for_depth(CascadeData cascades, float view_depth) {
  if (cascades.count == 0u || view_depth > cascades.splits[cascades.count - 1u]) {
    return 0xffffffffu;
  }
  for (uint i = 0u; i < cascades.count && i < 4u; ++i) {
    if (view_depth <= cascades.splits[i]) {
      return i;
    }
  }
  return 0xffffffffu;
}

float cascaded_shadow_factor(
  CascadeData cascades,
  float4x4 view,
  float3 world_pos,
  float3 normal,
  float3 light_dir,
  float shadow_bias
) {
  const float view_depth = -mul(view, float4(world_pos, 1.0)).z;
  const uint cascade = cascade_for_depth(cascades, view_depth);
  if (cascade == 0xffffffffu) {
    return 1.0;
  }
  float visibility =
    sample_cascade_pcf(cascades, cascade, world_pos, normal, light_dir, shadow_bias);
  if (cascade + 1u < cascades.count && cascades.blend > 0.0) {
    const float previous_split = cascade == 0u ? 0.0 : cascades.splits[cascade - 1u];
    const float span = max(cascades.splits[cascade] - previous_split, 1e-4);
    const float blend_start = cascades.splits[cascade] - span * cascades.blend;
    if (view_depth > blend_start) {
      const float next_visibility =
        sample_cascade_pcf(cascades, cascade + 1u, world_pos, normal, light_dir, shadow_bias);
      const float blend = smoothstep(blend_start, cascades.splits[cascade], view_depth);
      visibility = lerp(visibility, next_visibility, blend);
    }
  }
  const float last_start = cascades.splits[cascades.count - 1u] * 0.9;
  if (cascade == cascades.count - 1u && view_depth > last_start) {
    visibility = lerp(
      visibility,
      1.0,
      smoothstep(last_start, cascades.splits[cascades.count - 1u], view_depth)
    );
  }
  return saturate(visibility);
}

float3 cascade_debug_color(CascadeData cascades, float4x4 view, float3 world_pos) {
  const float view_depth = -mul(view, float4(world_pos, 1.0)).z;
  const uint cascade = cascade_for_depth(cascades, view_depth);
  if (cascade == 0u) {
    return float3(0.15, 0.9, 0.3);
  }
  if (cascade == 1u) {
    return float3(0.2, 0.5, 1.0);
  }
  if (cascade == 2u) {
    return float3(1.0, 0.85, 0.2);
  }
  return float3(1.0, 0.25, 0.2);
}

float point_light_attenuation(float distance_to_light, float range) {
  if (distance_to_light <= 0.0001 || range <= 0.0001) {
    return 0.0;
  }
  const float ratio = saturate(distance_to_light / range);
  const float window = pow(saturate(1.0 - pow(ratio, 4.0)), 2.0);
  return window / (distance_to_light * distance_to_light + 0.01);
}

float distribution_ggx(float ndoth, float a2) {
  const float denominator = ndoth * ndoth * (a2 - 1.0) + 1.0;
  return a2 / max(3.14159265359 * denominator * denominator, 1e-6);
}

float visibility_smith_ggx_correlated(float ndotv, float ndotl, float a) {
  const float a2 = a * a;
  const float lambda_v = ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2);
  const float lambda_l = ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2);
  return 0.5 / max(lambda_v + lambda_l, 1e-5);
}

float3 fresnel_schlick(float3 f0, float vdot_h) {
  return f0 + (1.0 - f0) * pow(saturate(1.0 - vdot_h), 5.0);
}

float3 diffuse_lambert(float3 albedo) {
  return albedo / 3.14159265359;
}

float3 diffuse_burley(float3 albedo, float roughness, float ndotl, float ndotv, float ldotv) {
  const float fd90 = 0.5 + 2.0 * roughness * ldotv * ldotv;
  const float light_scatter = 1.0 + (fd90 - 1.0) * pow(1.0 - saturate(ndotl), 5.0);
  const float view_scatter = 1.0 + (fd90 - 1.0) * pow(1.0 - saturate(ndotv), 5.0);
  return albedo / 3.14159265359 * light_scatter * view_scatter;
}

float3 diffuse_eon(float3 albedo, float roughness, float ndotl, float ndotv, float ldotv) {
  const float sigma = saturate(roughness);
  const float sigma2 = sigma * sigma;
  const float a_term = 1.0 / (1.0 + 0.5 * sigma2);
  const float b_term = sigma2 / (sigma2 + 0.33);
  const float sin_i = sqrt(saturate(1.0 - ndotl * ndotl));
  const float sin_o = sqrt(saturate(1.0 - ndotv * ndotv));
  const float max_cos = max(ndotl, ndotv);
  const float cos_difference = max(ldotv - sin_i * sin_o, 0.0);
  const float grazing = max_cos > 1e-4 ? cos_difference / max_cos : 0.0;
  const float energy = 1.0 / (1.0 + b_term * 0.5);
  return albedo / 3.14159265359 * saturate((a_term + b_term * grazing) * energy);
}

float3 eval_diffuse(
  float3 albedo,
  float roughness,
  float ndotl,
  float ndotv,
  float ldotv,
  uint diffuse_model
) {
  if (diffuse_model == 1u) {
    return diffuse_burley(albedo, roughness, ndotl, ndotv, ldotv);
  }
  if (diffuse_model == 2u) {
    return diffuse_lambert(albedo);
  }
  return diffuse_eon(albedo, roughness, ndotl, ndotv, ldotv);
}

float diffuse_ibl_factor(float roughness, float ndotv, uint diffuse_model) {
  if (diffuse_model == 1u) {
    const float fd90 = 0.5 + 2.0 * roughness * ndotv * ndotv;
    return 1.0 + (fd90 - 1.0) * pow(1.0 - saturate(ndotv), 5.0);
  }
  if (diffuse_model == 2u) {
    return 1.0;
  }
  return lerp(1.0, 1.0 / (1.0 + roughness * roughness), pow(1.0 - saturate(ndotv), 2.0));
}

float3 gtao_multi_bounce(float ao, float3 albedo) {
  const float3 a = 2.0404 * albedo - 0.3324;
  const float3 b = -4.7951 * albedo + 0.6417;
  const float3 c = 2.7552 * albedo + 0.6903;
  return max(float3(ao, ao, ao), ((float3(ao, ao, ao) * a + b) * ao + c) * ao);
}

float3 eval_pbr_light(
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir,
  float3 light_dir,
  float3 radiance,
  uint diffuse_model
) {
  const float ndotl = saturate(dot(normal, light_dir));
  if (ndotl <= 0.0) {
    return float3(0.0, 0.0, 0.0);
  }
  const float3 half_dir = normalize(view_dir + light_dir + float3(1e-5, 0.0, 0.0));
  const float ndotv = saturate(dot(normal, view_dir)) + 0.0001;
  const float ndoth = saturate(dot(normal, half_dir));
  const float hdotv = saturate(dot(half_dir, view_dir));
  const float ldotv = saturate(dot(light_dir, view_dir));

  const float a = roughness * roughness;
  const float a2 = a * a;
  const float distribution = distribution_ggx(ndoth, a2);
  const float visibility = visibility_smith_ggx_correlated(ndotv, ndotl, a);
  const float3 fresnel = fresnel_schlick(f0, hdotv);
  const float3 fss_ess = fresnel * visibility;
  const float e_ss = env_brdf_approx(float3(1.0, 1.0, 1.0), roughness, ndotv).x;
  const float e_ms = saturate(1.0 - e_ss);
  const float3 f_avg = f0 + (1.0 - f0) / 21.0;
  const float3 fms = fss_ess * f_avg / max(1.0 - e_ms * f_avg, 1e-4);
  const float3 specular = distribution * (fss_ess + fms);
  const float3 diffuse = eval_diffuse(albedo, roughness, ndotl, ndotv, ldotv, diffuse_model)
    * (1.0 - fresnel) * (1.0 - metallic);
  return (diffuse + specular) * radiance * ndotl;
}

float3 eval_local_light(
  LocalLightData light,
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir,
  float3 world_pos,
  uint diffuse_model
) {
  const float range = light.position_range.w;
  const float3 to_light = light.position_range.xyz - world_pos;
  const float dist_sq = dot(to_light, to_light);
  if (dist_sq <= 1e-8 || range <= 1e-4 || dist_sq >= range * range) {
    return float3(0.0, 0.0, 0.0);
  }
  const float distance_to_light = sqrt(dist_sq);
  const float3 light_dir = to_light / distance_to_light;
  float cone_dot = 1.0;
  if (light.type_outer_pad.x > 0.5) {
    cone_dot = dot(-light_dir, normalize(light.direction_inner.xyz));
    if (cone_dot <= light.type_outer_pad.y) {
      return float3(0.0, 0.0, 0.0);
    }
  }
  float3 radiance = light.color_intensity.rgb * light.color_intensity.w
    * point_light_attenuation(distance_to_light, range);
  if (light.type_outer_pad.x > 0.5) {
    radiance *= smoothstep(light.type_outer_pad.y, light.direction_inner.w, cone_dot);
  }
  return eval_pbr_light(
    albedo,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    light_dir,
    radiance,
    diffuse_model
  );
}

float3 eval_local_lights(
  LocalLightData* fallback_lights,
  uint fallback_count,
  LocalLightData* cluster_lights,
  ClusterGrid* cluster_grid,
  uint* cluster_light_indices,
  uint cluster_light_count,
  float cluster_z_scale,
  float cluster_z_bias,
  uint cluster_valid,
  float2 screen_uv,
  float view_z,
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir,
  float3 world_pos,
  uint diffuse_model
) {
  float3 result = float3(0.0, 0.0, 0.0);
  if (cluster_valid != 0u) {
    const uint x = min(uint(max(screen_uv.x, 0.0) * float(kClusterGridX)), kClusterGridX - 1u);
    const uint y = min(uint(max(screen_uv.y, 0.0) * float(kClusterGridY)), kClusterGridY - 1u);
    const float slice_value = log(max(view_z, 1e-4)) * cluster_z_scale + cluster_z_bias;
    const uint z = min(uint(max(slice_value, 0.0)), kClusterGridZ - 1u);
    const uint cluster_index = (z * kClusterGridY + y) * kClusterGridX + x;
    const ClusterGrid cell = cluster_grid[cluster_index];
    const uint count = min(cell.count, kClusterMaxLights);
    for (uint i = 0u; i < count; ++i) {
      const uint light_index = cluster_light_indices[cell.offset + i];
      if (light_index >= cluster_light_count) {
        continue;
      }
      result += eval_local_light(
        cluster_lights[light_index],
        albedo,
        metallic,
        roughness,
        f0,
        normal,
        view_dir,
        world_pos,
        diffuse_model
      );
    }
  } else {
    const uint count = min(fallback_count, 32u);
    for (uint i = 0u; i < count; ++i) {
      result += eval_local_light(
        fallback_lights[i],
        albedo,
        metallic,
        roughness,
        f0,
        normal,
        view_dir,
        world_pos,
        diffuse_model
      );
    }
  }
  return result;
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
  float ibl_intensity,
  uint diffuse_model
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
  const float3 specular_single = sky * env_brdf_approx(f0, roughness, ndotv);
  const float e_ss = env_brdf_approx(float3(1.0, 1.0, 1.0), roughness, ndotv).x;
  const float e_ms = saturate(1.0 - e_ss);
  const float3 f_avg = f0 + (1.0 - f0) / 21.0;
  const float3 specular_multi =
    specular_single * f_avg / max(1.0 - e_ms * f_avg, 1e-4);
  const float3 specular = specular_single + specular_multi;
  const float3 specular_energy = saturate(env_brdf_approx(f0, roughness, ndotv));
  const float3 diffuse_energy = saturate(1.0 - specular_energy);
  const float3 irradiance = environment_irradiance(normal, sky_zenith, sky_horizon, ground_color);
  const float3 diffuse = irradiance * albedo * (1.0 - metallic) * diffuse_energy
    * diffuse_ibl_factor(roughness, ndotv, diffuse_model);
  return (diffuse + specular) * ibl_intensity;
}
