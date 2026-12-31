#include "bindless.slang"
#include "hierro_scene_skinning.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct GpuSceneDraw {
  Vertex* verts;
  uint* indices;
  float4x4 model;
  float4x4 normal_matrix;
  float4 base_color;
  float4 emissive;
  float4 color_tint;
  float4 emissive_add;
  float metallic;
  float roughness;
  float normal_scale;
  float alpha_cutoff;
  uint albedo_tex;
  uint albedo_samp;
  uint mr_tex;
  uint mr_samp;
  uint normal_tex;
  uint normal_samp;
  uint skinning_valid;
  uint pad0;
  SkinVertex* skin_weights_address;
  float4x4* joint_matrices_address;
};

struct GbufferFrame {
  float4x4 view_proj;
};

struct Push {
  GpuSceneDraw* draws;
  GbufferFrame* frame;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float3 normal : TEXCOORD1;
  float4 world_tangent : TEXCOORD2;
  nointerpolation uint draw_id : TEXCOORD3;
};

[shader("vertex")] VSOut
vertMain(uint vid : SV_VertexID, uint base_instance : SV_StartInstanceLocation) {
  const GpuSceneDraw draw = push.draws[base_instance];
  const GbufferFrame frame = *push.frame;
  const uint vertex_index = draw.indices[vid];
  Vertex v = draw.verts[vertex_index];
  float4 local_pos = float4(v.pos[0], v.pos[1], v.pos[2], 1.0);
  float3 local_normal = float3(v.normal[0], v.normal[1], v.normal[2]);
  float3 local_tangent = float3(v.tangent[0], v.tangent[1], v.tangent[2]);
  if (draw.skinning_valid != 0) {
    const float4x4 skin = compute_skin_matrix(
      draw.skin_weights_address,
      draw.joint_matrices_address,
      draw.skinning_valid,
      vertex_index
    );
    local_pos = mul(skin, local_pos);
    local_normal = mul((float3x3)skin, local_normal);
    local_tangent = mul((float3x3)skin, local_tangent);
  }
  float4 world = mul(draw.model, float4(local_pos.xyz, 1.0));
  VSOut o;
  o.pos = mul(frame.view_proj, world);
  o.uv = float2(v.uv[0], v.uv[1]);
  o.normal = normalize(mul((float3x3)draw.normal_matrix, local_normal));
  float3 tangent = mul((float3x3)draw.normal_matrix, local_tangent);
  const float tangent_length = length(tangent);
  tangent = tangent_length > 1e-5 ? tangent / tangent_length : float3(1.0, 0.0, 0.0);
  o.world_tangent = float4(tangent, v.tangent[3]);
  o.draw_id = base_instance;
  return o;
}

float3 tangent_fallback(float3 normal) {
  const float3 axis = abs(normal.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
  return normalize(cross(normal, axis));
}

bool has_albedo(GpuSceneDraw draw) {
  return draw.albedo_tex != 0xffffffffu && draw.albedo_samp != 0xffffffffu;
}

bool has_mr(GpuSceneDraw draw) {
  return draw.mr_tex != 0xffffffffu && draw.mr_samp != 0xffffffffu;
}

bool has_normal(GpuSceneDraw draw) {
  return draw.normal_tex != 0xffffffffu && draw.normal_samp != 0xffffffffu;
}

float3 apply_normal_map(GpuSceneDraw draw, VSOut input, float3 normal) {
  if (!has_normal(draw)) {
    return normal;
  }
  float3 tangent_normal =
    hierro_texture(draw.normal_tex).Sample(hierro_sampler(draw.normal_samp), input.uv).xyz * 2.0
    - 1.0;
  if (dot(tangent_normal, tangent_normal) < 1e-6) {
    return normal;
  }
  tangent_normal.x *= draw.normal_scale;
  tangent_normal.y *= draw.normal_scale;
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

float4 sample_albedo(GpuSceneDraw draw, VSOut input) {
  float4 albedo = draw.base_color;
  if (has_albedo(draw)) {
    albedo *= hierro_texture(draw.albedo_tex).Sample(hierro_sampler(draw.albedo_samp), input.uv);
  }
  albedo *= draw.color_tint;
  albedo.rgb = lerp(albedo.rgb, float3(1.0, 1.0, 1.0), saturate(draw.emissive_add.a));
  return albedo;
}

GBufferOut shade_fragment(GpuSceneDraw draw, VSOut input, float4 albedo) {
  float metallic = draw.metallic;
  float roughness = draw.roughness;
  if (has_mr(draw)) {
    const float4 mr = hierro_texture(draw.mr_tex).Sample(hierro_sampler(draw.mr_samp), input.uv);
    roughness = mr.g;
    metallic = mr.b;
  }
  roughness = clamp(roughness, 0.04, 1.0);
  const float3 normal = apply_normal_map(draw, input, normalize(input.normal));
  // Geometric specular anti-aliasing (Tokuyoshi/Kaplanyan, used by UE/Filament/Bevy):
  // widen roughness from screen-space normal variance to suppress sub-pixel fireflies.
  const float3 dndx = ddx(normal);
  const float3 dndy = ddy(normal);
  const float normal_variance = min(0.25 * (dot(dndx, dndx) + dot(dndy, dndy)), 0.18);
  const float alpha = roughness * roughness;
  const float filtered_alpha = sqrt(clamp(alpha * alpha + normal_variance, 0.0, 1.0));
  roughness = clamp(sqrt(filtered_alpha), 0.04, 1.0);

  GBufferOut output;
  output.albedo_metallic = float4(albedo.rgb, metallic);
  output.normal_roughness = float4(normal, roughness);
  output.emissive_mask = float4(draw.emissive.rgb + draw.emissive_add.rgb, 1.0);
  return output;
}

[shader("fragment")] GBufferOut fragMain(VSOut input) {
  const GpuSceneDraw draw = push.draws[input.draw_id];
  const float4 albedo = sample_albedo(draw, input);
  return shade_fragment(draw, input, albedo);
}

[shader("fragment")] GBufferOut fragMaskMain(VSOut input) {
  const GpuSceneDraw draw = push.draws[input.draw_id];
  const float4 albedo = sample_albedo(draw, input);
  if (albedo.a < draw.alpha_cutoff) {
    discard;
  }
  return shade_fragment(draw, input, albedo);
}
