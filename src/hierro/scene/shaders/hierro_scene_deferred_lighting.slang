#include "bindless.slang"
#include "hierro_scene_pbr.slang"
#include "hierro_scene_screen.slang"

struct DeferredLightingUbo {
  float4x4 inv_view_proj;
  float4x4 view;
  float4 camera_pos;
  float4 light_dir;
  float4 light_color;
  float4 clear_color;
  float4 ambient_color; // rgb = ambient color, a = ambient intensity
  float4 sh_irradiance[9];
  uint env_cubemap_tex;
  uint env_cubemap_sampler;
  float env_max_mip;
  float env_intensity;
  float4 env_rotation; // x = cos(rot), y = sin(rot)
  float shadow_bias;
  float shadow_texel;
  uint use_shadow;
  uint local_light_count;
  uint apply_tonemap;
  uint diffuse_model;
  uint pad0;
  uint pad1;
  LocalLightData local_lights[32];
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
  LocalLightData* cluster_lights;
  ClusterGrid* cluster_grid;
  uint* cluster_light_indices;
  uint cluster_light_count;
  float cluster_z_scale;
  float cluster_z_bias;
  uint cluster_valid;
  uint ao_tex;
  uint ao_samp;
  uint contact_shadow_tex;
  uint contact_shadow_samp;
  uint ao_flags;
  uint contact_shadow_flags;
};

float3 safe_normalize(float3 v, float3 fallback) {
  const float len2 = dot(v, v);
  return (len2 > 1e-8 && isfinite(len2)) ? v / sqrt(len2) : fallback;
}

float3 sanitize_color(float3 c) {
  return all(isfinite(c)) ? max(c, 0.0) : float3(0.0);
}

[[vk::push_constant]]
Push push;

[shader("vertex")] FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

  [shader("fragment")] float4 fragMain(FullscreenVSOut input) :
  SV_Target {
  const float depth =
    hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), input.uv).r;
  if (depth <= 1e-5) {
    const float3 clear = sanitize_color(
      push.ubo->apply_tonemap != 0u
        ? aces_filmic(push.ubo->clear_color.rgb)
        : push.ubo->clear_color.rgb
    );
    return float4(clear, 1.0);
  }

  const float4 emissive_mask =
    hierro_texture(push.emissive_tex).Sample(hierro_sampler(push.emissive_samp), input.uv);
  if (emissive_mask.a < 0.5) {
    const float3 clear = sanitize_color(
      push.ubo->apply_tonemap != 0u
        ? aces_filmic(push.ubo->clear_color.rgb)
        : push.ubo->clear_color.rgb
    );
    return float4(clear, 1.0);
  }
  const float4 albedo_metallic =
    hierro_texture(push.albedo_tex).Sample(hierro_sampler(push.albedo_samp), input.uv);
  const float4 normal_roughness =
    hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
  const float3 world_pos = reconstruct_world(push.ubo->inv_view_proj, input.uv, depth);

  const float3 albedo = sanitize_color(albedo_metallic.rgb);
  const float metallic = albedo_metallic.a;
  const float roughness = clamp(normal_roughness.a, 0.04, 1.0);
  const float3 normal = safe_normalize(normal_roughness.xyz, float3(0.0, 1.0, 0.0));
  const float3 view_dir = safe_normalize(
    push.ubo->camera_pos.xyz - world_pos,
    float3(0.0, 0.0, 1.0)
  );
  const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);

  const float view_z = -mul(push.ubo->view, float4(world_pos, 1.0)).z;
  const float3 directional_light_dir = safe_normalize(
    -push.ubo->light_dir.xyz,
    float3(0.0, 1.0, 0.0)
  );
  const float ndotl = dot(normal, directional_light_dir);
  float contact_shadow_visibility = 1.0;
  if (
    (push.contact_shadow_flags & 1u) != 0u
    && (ndotl > 0.0 || (push.contact_shadow_flags & 2u) != 0u)
  ) {
    const float raw_cs = hierro_texture(push.contact_shadow_tex)
                           .SampleLevel(hierro_sampler(push.contact_shadow_samp), input.uv, 0.0).r;
    contact_shadow_visibility = isfinite(raw_cs) ? saturate(raw_cs) : 1.0;
  }
  float3 direct = float3(0.0, 0.0, 0.0);
  if (ndotl > 0.0) {
    const float csm_visibility = cascaded_shadow_factor_at_depth(
      push.ubo->cascades,
      view_z,
      world_pos,
      normal,
      directional_light_dir,
      push.ubo->shadow_bias
    );
    const float visibility = min(csm_visibility, contact_shadow_visibility);
    direct = eval_pbr_light(
      albedo,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      directional_light_dir,
      push.ubo->light_color.rgb * visibility,
      push.ubo->diffuse_model
    );
  }
  if (
    (push.cluster_valid != 0u && push.cluster_light_count > 0u)
    || (push.cluster_valid == 0u && push.ubo->local_light_count > 0u)
  ) {
    direct += eval_local_lights(
      &push.ubo->local_lights[0],
      push.ubo->local_light_count,
      push.cluster_lights,
      push.cluster_grid,
      push.cluster_light_indices,
      push.cluster_light_count,
      push.cluster_z_scale,
      push.cluster_z_bias,
      push.cluster_valid,
      input.uv,
      view_z,
      albedo,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      world_pos,
      push.ubo->diffuse_model
    );
  }

  float3 indirect;
  if (push.ubo->env_cubemap_tex != 0xffffffffu) {
    indirect = ibl_lighting(
      albedo,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      push.ubo->sh_irradiance,
      push.ubo->env_cubemap_tex,
      push.ubo->env_cubemap_sampler,
      push.ubo->env_max_mip,
      push.ubo->env_intensity,
      push.ubo->env_rotation
    );
  } else {
    indirect = ambient_lighting(
      albedo,
      metallic,
      push.ubo->ambient_color.rgb,
      push.ubo->ambient_color.a
    );
  }
  float ao = 1.0;
  float3 ao_rgb = float3(1.0, 1.0, 1.0);
  if ((push.ao_flags & 1u) != 0u) {
    const float raw_ao = hierro_texture(push.ao_tex)
                           .SampleLevel(hierro_sampler(push.ao_samp), input.uv, 0.0).r;
    ao = isfinite(raw_ao) ? saturate(raw_ao) : 1.0;
    ao_rgb = (push.ao_flags & 2u) != 0u ? gtao_multi_bounce(ao, albedo) : float3(ao, ao, ao);
    indirect *= ao_rgb;
  }
  float3 hdr = indirect + direct + sanitize_color(emissive_mask.rgb);
  if ((push.ao_flags & 4u) != 0u) {
    hdr = float3(ao, ao, ao);
  }
  if ((push.contact_shadow_flags & 2u) != 0u) {
    hdr = float3(contact_shadow_visibility, contact_shadow_visibility, contact_shadow_visibility);
  }
  if (push.ubo->cascades.debug != 0u && push.ubo->cascades.count > 0u) {
    hdr = lerp(hdr, cascade_debug_color(push.ubo->cascades, push.ubo->view, world_pos) * 0.6, 0.15);
  }
  const float3 color = sanitize_color(push.ubo->apply_tonemap != 0u ? aces_filmic(hdr) : hdr);
  return float4(color, 1.0);
}
