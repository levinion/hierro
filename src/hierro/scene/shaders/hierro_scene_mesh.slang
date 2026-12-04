#include "bindless.slang"
#include "hierro_scene_sky.slang"
#include "hierro_scene_pbr.slang"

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
  float alpha_cutoff;
  PointLightData point_lights[8];
  CascadeData cascades;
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
  if (ubo.alpha_cutoff > 0.0 && albedo.a < ubo.alpha_cutoff) {
    discard;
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
  const float visibility = cascaded_shadow_factor(
    ubo.cascades,
    ubo.view,
    input.world_pos,
    normal,
    directional_light_dir,
    ubo.shadow_bias
  );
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
    const float attenuation = point_light_attenuation(distance_to_light, range);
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

  const float3 ibl = environment_lighting(
    albedo.rgb,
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
  float3 hdr = ibl + direct + ubo.emissive.rgb;
  if (ubo.cascades.debug != 0u && ubo.cascades.count > 0u) {
    hdr = lerp(
      hdr,
      cascade_debug_color(ubo.cascades, ubo.view, input.world_pos) * 0.6,
      0.15
    );
  }
  const float3 color = ubo.apply_tonemap != 0u ? aces_filmic(hdr) : hdr;
  return float4(color, albedo.a);
}
