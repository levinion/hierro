#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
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
  return o;
}

float shadow_factor(float3 world_pos) {
  SceneUbo ubo = *push.ubo;
  if (ubo.use_shadow == 0u) {
    return 1.0;
  }
  float4 light_space = mul(ubo.light_view_proj, float4(world_pos, 1.0));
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
      float2 offset = float2(x, y) * ubo.shadow_texel;
      float depth = shadow_map.Sample(shadow_sampler, uv + offset).r;
      visibility += (projected.z - ubo.shadow_bias > depth) ? 0.0 : 1.0;
    }
  }
  return visibility / 9.0;
}

float3 aces_filmic(float3 color) {
  color *= 0.6;
  return (color * (2.51 * color + 0.03)) / (color * (2.43 * color + 0.59) + 0.14);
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

  const float PI = 3.14159265359;
  float3 normal = normalize(input.normal);
  float3 view_dir = normalize(ubo.camera_pos.xyz - input.world_pos);
  float3 light_dir = normalize(-ubo.light_dir.xyz);
  float3 half_dir = normalize(view_dir + light_dir);

  float ndotl = saturate(dot(normal, light_dir));
  float ndotv = saturate(dot(normal, view_dir)) + 0.0001;
  float ndoth = saturate(dot(normal, half_dir));
  float hdotv = saturate(dot(half_dir, view_dir));

  float a = roughness * roughness;
  float a2 = a * a;
  float denominator = ndoth * ndoth * (a2 - 1.0) + 1.0;
  float distribution = a2 / (PI * denominator * denominator);
  float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
  float geometry = (ndotv / (ndotv * (1.0 - k) + k)) * (ndotl / (ndotl * (1.0 - k) + k));
  float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo.rgb, metallic);
  float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - hdotv, 5.0);
  float3 specular = (distribution * geometry * fresnel) / (4.0 * ndotv * ndotl + 0.0001);
  float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * albedo.rgb / PI;

  float visibility = shadow_factor(input.world_pos);
  float3 direct = (diffuse + specular) * ubo.light_color.rgb * ndotl * visibility;
  float3 ambient = albedo.rgb * 0.03;
  float3 color = aces_filmic(ambient + direct + ubo.emissive.rgb);
  return float4(color, albedo.a);
}
