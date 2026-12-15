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

struct ShadowFrame {
  float4x4 cascade_view_proj;
};

struct Push {
  GpuSceneDraw* draws;
  ShadowFrame* frame;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  nointerpolation uint draw_id : TEXCOORD1;
};

[shader("vertex")] VSOutput
vertMain(uint vid : SV_VertexID, uint base_instance : SV_StartInstanceLocation) {
  const GpuSceneDraw draw = push.draws[base_instance];
  const ShadowFrame frame = *push.frame;
  const uint vertex_index = draw.indices[vid];
  Vertex v = draw.verts[vertex_index];
  float4 local_pos = float4(v.pos[0], v.pos[1], v.pos[2], 1.0);
  if (draw.skinning_valid != 0) {
    const float4x4 skin = compute_skin_matrix(
      draw.skin_weights_address,
      draw.joint_matrices_address,
      draw.skinning_valid,
      vertex_index
    );
    local_pos = mul(skin, local_pos);
  }
  float4 world = mul(draw.model, float4(local_pos.xyz, 1.0));
  VSOutput o;
  o.pos = mul(frame.cascade_view_proj, world);
  o.uv = float2(v.uv[0], v.uv[1]);
  o.draw_id = base_instance;
  return o;
}

[shader("fragment")] void fragMaskMain(VSOutput input) {
  const GpuSceneDraw draw = push.draws[input.draw_id];
  if (draw.alpha_cutoff > 0.0 && draw.albedo_tex != 0xffffffffu) {
    float4 albedo =
      hierro_texture(draw.albedo_tex).Sample(hierro_sampler(draw.albedo_samp), input.uv);
    if (albedo.a < draw.alpha_cutoff) {
      discard;
    }
  }
}
