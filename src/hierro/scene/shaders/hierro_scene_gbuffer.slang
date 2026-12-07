#include "bindless.slang"
#include "hierro_scene_skinning.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct GbufferUbo {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
  float4x4 normal_matrix;
  float4 base_color;
  float4 emissive;
  float4 color_tint;
  float4 emissive_add;
  float4 material_params; // x=normal_scale, y=has_albedo, z=has_mr, w=has_normal
  uint albedo_tex;
  uint albedo_samp;
  uint mr_tex;
  uint mr_samp;
  uint normal_tex;
  uint normal_samp;
  float alpha_cutoff;
  uint skinning_valid;
  SkinVertex* skin_weights_address;
  float4x4* joint_matrices_address;
};

struct Push {
  Vertex* verts;
  uint* indices;
  GbufferUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float3 world_pos : TEXCOORD1;
  float3 normal : TEXCOORD2;
  float4 world_tangent : TEXCOORD3;
};

[shader("vertex")] VSOut vertMain(uint vid : SV_VertexID) {
  const uint vertex_index = push.indices[vid];
  Vertex v = push.verts[vertex_index];
  GbufferUbo ubo = *push.ubo;
  const float4x4 skin = compute_skin_matrix(
    ubo.skin_weights_address,
    ubo.joint_matrices_address,
    ubo.skinning_valid,
    vertex_index
  );
  const float4 local_pos = mul(skin, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  const float3 local_normal = mul((float3x3)skin, float3(v.normal[0], v.normal[1], v.normal[2]));
  const float3 local_tangent =
    mul((float3x3)skin, float3(v.tangent[0], v.tangent[1], v.tangent[2]));
  float4 world = mul(ubo.model, float4(local_pos.xyz, 1.0));
  VSOut o;
  o.pos = mul(ubo.proj, mul(ubo.view, world));
  o.uv = float2(v.uv[0], v.uv[1]);
  o.world_pos = world.xyz;
  o.normal = normalize(mul((float3x3)ubo.normal_matrix, local_normal));
  float3 tangent = mul((float3x3)ubo.normal_matrix, local_tangent);
  const float tangent_length = length(tangent);
  tangent = tangent_length > 1e-5 ? tangent / tangent_length : float3(1.0, 0.0, 0.0);
  o.world_tangent = float4(tangent, v.tangent[3]);
  return o;
}

float3 tangent_fallback(float3 normal) {
  const float3 axis = abs(normal.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
  return normalize(cross(normal, axis));
}

float3 apply_normal_map(GbufferUbo ubo, VSOut input, float3 normal) {
  if (ubo.material_params.w < 0.5) {
    return normal;
  }
  const float3 tangent_normal =
    hierro_texture(ubo.normal_tex).Sample(hierro_sampler(ubo.normal_samp), input.uv).xyz * 2.0
    - 1.0;
  if (dot(tangent_normal, tangent_normal) < 1e-6) {
    return normal;
  }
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

struct GBufferOut {
  float4 albedo_metallic : SV_Target0;
  float4 normal_roughness : SV_Target1;
  float4 emissive_mask : SV_Target2;
};

float4 sample_albedo(GbufferUbo ubo, VSOut input) {
  float4 albedo = ubo.base_color;
  if (ubo.material_params.y > 0.5) {
    albedo *= hierro_texture(ubo.albedo_tex).Sample(hierro_sampler(ubo.albedo_samp), input.uv);
  }
  albedo *= ubo.color_tint;
  albedo.rgb = lerp(albedo.rgb, float3(1.0, 1.0, 1.0), saturate(ubo.emissive_add.a));
  return albedo;
}

GBufferOut shade_fragment(VSOut input, float4 albedo) {
  GbufferUbo ubo = *push.ubo;
  float metallic = 0.0;
  float roughness = 0.5;
  if (ubo.material_params.z > 0.5) {
    const float4 mr = hierro_texture(ubo.mr_tex).Sample(hierro_sampler(ubo.mr_samp), input.uv);
    roughness = mr.g;
    metallic = mr.b;
  }
  roughness = clamp(roughness, 0.04, 1.0);
  const float3 normal = apply_normal_map(ubo, input, normalize(input.normal));

  GBufferOut output;
  output.albedo_metallic = float4(albedo.rgb, metallic);
  output.normal_roughness = float4(normal, roughness);
  output.emissive_mask = float4(ubo.emissive.rgb + ubo.emissive_add.rgb, 1.0);
  return output;
}

[shader("fragment")] GBufferOut fragMain(VSOut input) {
  const float4 albedo = sample_albedo(*push.ubo, input);
  return shade_fragment(input, albedo);
}

  [shader("fragment")] GBufferOut fragMaskMain(VSOut input) {
  const float4 albedo = sample_albedo(*push.ubo, input);
  if (albedo.a < push.ubo->alpha_cutoff) {
    discard;
  }
  return shade_fragment(input, albedo);
}
