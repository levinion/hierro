#include "bindless.slang"
#include "hierro_scene_sky.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct PointLightData {
  float4 position_range;
  float4 color_intensity;
};

struct SceneUbo {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
  float4x4 light_view_proj;
  float4x4 normal_matrix;
  float4 base_color;
  float4 light_dir;
  float4 light_color;
  float4 emissive;
  float4 camera_pos;
  float metallic;
  float roughness;
  float shadow_bias;
  float shadow_texel;
  uint has_albedo;
  uint has_metallic_roughness;
  uint use_shadow;
  uint albedo_tex;
  uint albedo_samp;
  uint mr_tex;
  uint mr_samp;
  uint shadow_tex;
  uint shadow_samp;
  float shadow_pad0;
  float shadow_pad1;
  float shadow_pad2;
  float4 sky_zenith;
  float4 sky_horizon;
  float4 ground_color;
  float4 sun_dir;
  float4 sun_color;
  float ibl_intensity;
  float normal_scale;
  uint has_normal;
  uint normal_tex;
  uint normal_samp;
  uint point_light_count;
  uint apply_tonemap;
  uint point_light_pad1;
  PointLightData point_lights[8];
};

struct Push {
  Vertex* verts;
  uint* indices;
  SceneUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float3 world_pos : TEXCOORD1;
  float3 normal : TEXCOORD2;
  float4 world_tangent : TEXCOORD3;
};

[shader("vertex")]
VSOutput vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  SceneUbo ubo = *push.ubo;
  float4 world = mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  VSOutput o;
  o.pos = mul(ubo.proj, mul(ubo.view, world));
  o.uv = float2(v.uv[0], v.uv[1]);
  o.world_pos = world.xyz;
  o.normal = normalize(mul((float3x3)ubo.normal_matrix, float3(v.normal[0], v.normal[1], v.normal[2])));
  float3 world_tangent =
    mul((float3x3)ubo.normal_matrix, float3(v.tangent[0], v.tangent[1], v.tangent[2]));
  const float tangent_length = length(world_tangent);
  world_tangent = tangent_length > 1e-5 ? world_tangent / tangent_length : float3(1.0, 0.0, 0.0);
  o.world_tangent = float4(world_tangent, v.tangent[3]);
  return o;
}

float shadow_factor(float3 world_pos, float3 normal, float3 light_dir) {
  SceneUbo ubo = *push.ubo;
  if (ubo.use_shadow == 0u) {
    return 1.0;
  }
  float3 biased_pos = world_pos + normal * (ubo.shadow_texel * 3.0);
  float slope_bias = max(
    ubo.shadow_bias * (1.0 - saturate(dot(normal, light_dir))),
    ubo.shadow_bias * 0.25
  );
  float4 light_space = mul(ubo.light_view_proj, float4(biased_pos, 1.0));
  float3 projected = light_space.xyz / light_space.w;
  if (
    projected.z < 0.0 || projected.z > 1.0
    || abs(projected.x) > 1.0 || abs(projected.y) > 1.0
  ) {
    return 1.0;
  }

  float2 uv = float2(projected.x * 0.5 + 0.5, projected.y * 0.5 + 0.5);
  Texture2D<float4> shadow_map = hierro_texture(ubo.shadow_tex);
  SamplerState shadow_sampler = hierro_sampler(ubo.shadow_samp);
  float visibility = 0.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      float2 offset = float2(x, y) * ubo.shadow_texel * 1.5;
      float depth = shadow_map.Sample(shadow_sampler, uv + offset).r;
      visibility += (projected.z - slope_bias > depth) ? 0.0 : 1.0;
    }
  }
  float edge = max(abs(projected.x), abs(projected.y));
  float fade = smoothstep(0.85, 1.0, edge);
  return lerp(visibility / 9.0, 1.0, fade);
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
  SceneUbo ubo,
  float3 albedo,
  float metallic,
  float roughness,
  float3 f0,
  float3 normal,
  float3 view_dir
) {
  const float3 reflected = reflect(-view_dir, normal);
  const float3 sky = sample_sky_radiance(
    reflected,
    roughness,
    ubo.sky_zenith.rgb,
    ubo.sky_horizon.rgb,
    ubo.ground_color.rgb,
    ubo.sun_dir.xyz,
    ubo.sun_color.rgb
  );
  const float ndotv = saturate(dot(normal, view_dir));
  const float3 specular = sky * env_brdf_approx(f0, roughness, ndotv);
  const float3 irradiance =
    environment_irradiance(normal, ubo.sky_zenith.rgb, ubo.sky_horizon.rgb, ubo.ground_color.rgb);
  const float3 diffuse = irradiance * albedo * (1.0 - metallic);
  return (diffuse + specular) * ubo.ibl_intensity;
}

float3 tangent_fallback(float3 normal) {
  const float3 axis =
    abs(normal.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
  return normalize(cross(normal, axis));
}

float3 apply_normal_map(SceneUbo ubo, VSOutput input, float3 normal) {
  if (ubo.has_normal == 0u) {
    return normal;
  }
  Texture2D<float4> normal_texture = hierro_texture(ubo.normal_tex);
  SamplerState normal_sampler = hierro_sampler(ubo.normal_samp);
  float3 tangent_normal = normal_texture.Sample(normal_sampler, input.uv).xyz * 2.0 - 1.0;
  if (dot(tangent_normal, tangent_normal) < 1e-6) {
    return normal;
  }
  tangent_normal.xy *= ubo.normal_scale;

  float3 tangent = input.world_tangent.xyz - normal * dot(input.world_tangent.xyz, normal);
  if (length(tangent) < 1e-4) {
    tangent = tangent_fallback(normal);
  } else {
    tangent = normalize(tangent);
  }
  const float handedness = input.world_tangent.w < 0.0 ? -1.0 : 1.0;
  const float3 bitangent = cross(normal, tangent) * handedness;
  return normalize(
    tangent * tangent_normal.x + bitangent * tangent_normal.y + normal * tangent_normal.z
  );
}

[shader("fragment")]
float4 fragMain(VSOutput input) : SV_Target {
  SceneUbo ubo = *push.ubo;
  float4 albedo = ubo.base_color;
  if (ubo.has_albedo != 0u) {
    Texture2D<float4> texture = hierro_texture(ubo.albedo_tex);
    SamplerState sampler = hierro_sampler(ubo.albedo_samp);
    albedo *= texture.Sample(sampler, input.uv);
  }

  float metallic = ubo.metallic;
  float roughness = ubo.roughness;
  if (ubo.has_metallic_roughness != 0u) {
    Texture2D<float4> texture = hierro_texture(ubo.mr_tex);
    SamplerState sampler = hierro_sampler(ubo.mr_samp);
    float4 mr = texture.Sample(sampler, input.uv);
    roughness = mr.g;
    metallic = mr.b;
  }
  roughness = clamp(roughness, 0.04, 1.0);

  const float3 view_dir = normalize(ubo.camera_pos.xyz - input.world_pos);
  const float3 base_normal = normalize(input.normal);
  const float3 normal = apply_normal_map(ubo, input, base_normal);
  const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo.rgb, metallic);

  const float3 directional_light_dir = normalize(-ubo.light_dir.xyz);
  const float visibility = shadow_factor(input.world_pos, normal, directional_light_dir);
  float3 direct = eval_pbr_light(
    albedo.rgb,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    directional_light_dir,
    ubo.light_color.rgb * visibility
  );

  for (uint i = 0u; i < ubo.point_light_count && i < 8u; ++i) {
    const float3 to_light = ubo.point_lights[i].position_range.xyz - input.world_pos;
    const float distance_to_light = length(to_light);
    const float range = ubo.point_lights[i].position_range.w;
    if (distance_to_light <= 0.0001 || range <= 0.0001) {
      continue;
    }
    const float3 light_dir = to_light / distance_to_light;
    const float ratio = saturate(distance_to_light / range);
    const float window = pow(saturate(1.0 - pow(ratio, 4.0)), 2.0);
    const float attenuation = window / (distance_to_light * distance_to_light + 0.01);
    const float3 radiance =
      ubo.point_lights[i].color_intensity.rgb * ubo.point_lights[i].color_intensity.w
      * attenuation;
    direct += eval_pbr_light(
      albedo.rgb,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      light_dir,
      radiance
    );
  }

  const float3 ibl =
    environment_lighting(ubo, albedo.rgb, metallic, roughness, f0, normal, view_dir);
  const float3 hdr = ibl + direct + ubo.emissive.rgb;
  const float3 color = ubo.apply_tonemap != 0u ? aces_filmic(hdr) : hdr;
  return float4(color, albedo.a);
}
