#pragma once

// Shared analytic sky radiance and tone mapping for the PBR and skybox passes.
// Returns HDR radiance; callers tone map with aces_filmic.

float3 aces_filmic(float3 color) {
  color = max(color, float3(0.0, 0.0, 0.0));
  color *= 0.6;
  return (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);
}

float3 sky_gradient(
  float3 direction,
  float3 sky_zenith,
  float3 sky_horizon,
  float3 ground_color
) {
  const float up = saturate(direction.y);
  const float down = saturate(-direction.y);
  const float3 upper = lerp(sky_horizon, sky_zenith, pow(up, 0.55));
  const float3 lower = lerp(sky_horizon, ground_color, pow(down, 0.7));
  return direction.y >= 0.0 ? upper : lower;
}

float3 sample_sky_radiance(
  float3 direction,
  float roughness,
  float3 sky_zenith,
  float3 sky_horizon,
  float3 ground_color,
  float3 sun_dir,
  float3 sun_color
) {
  direction = normalize(direction);
  const float3 base = sky_gradient(direction, sky_zenith, sky_horizon, ground_color);

  const float sun_length = length(sun_dir);
  sun_dir = sun_length > 1e-4 ? sun_dir / sun_length : float3(0.0, 1.0, 0.0);
  const float sun_cos = saturate(dot(direction, sun_dir));
  const float roughness_clamped = saturate(roughness);
  const float sun_power = lerp(1024.0, 8.0, roughness_clamped);
  const float sun_energy = lerp(12.0, 0.35, roughness_clamped);
  const float disk = pow(sun_cos, sun_power) * sun_energy;
  const float halo = pow(sun_cos, 8.0) * lerp(0.12, 0.25, roughness_clamped);
  return base + sun_color * (disk + halo);
}

float3 environment_irradiance(
  float3 normal,
  float3 sky_zenith,
  float3 sky_horizon,
  float3 ground_color
) {
  const float3 sky_average = lerp(sky_horizon, sky_zenith, 0.55);
  return lerp(ground_color, sky_average, saturate(normal.y * 0.5 + 0.5));
}

// Karis' analytic split-sum approximation, avoiding an external BRDF LUT.
float3 env_brdf_approx(float3 f0, float roughness, float ndotv) {
  const float4 c0 = float4(-1.0, -0.0275, -0.572, 0.022);
  const float4 c1 = float4(1.0, 0.0425, 1.04, -0.04);
  const float4 r = roughness * c0 + c1;
  const float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
  const float2 ab = float2(-1.04, 1.04) * a004 + r.zw;
  return f0 * ab.x + ab.y;
}
