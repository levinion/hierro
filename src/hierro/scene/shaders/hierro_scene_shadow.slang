#include "bindless.slang"
#include "hierro_scene_skinning.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct ShadowUbo {
  float4x4 model;
  float4x4 cascade_view_proj;
  uint albedo_tex;
  uint albedo_samp;
  float alpha_cutoff;
  uint skinning_valid;
  SkinVertex* skin_weights_address;
  float4x4* joint_matrices_address;
};

struct Push {
  Vertex* verts;
  uint* indices;
  ShadowUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")] VSOutput vertMain(uint vid : SV_VertexID) {
  const uint vertex_index = push.indices[vid];
  Vertex v = push.verts[vertex_index];
  ShadowUbo ubo = *push.ubo;
  float4 local_pos = float4(v.pos[0], v.pos[1], v.pos[2], 1.0);
  if (ubo.skinning_valid != 0) {
    const float4x4 skin = compute_skin_matrix(
      ubo.skin_weights_address,
      ubo.joint_matrices_address,
      ubo.skinning_valid,
      vertex_index
    );
    local_pos = mul(skin, local_pos);
  }
  float4 world = mul(ubo.model, float4(local_pos.xyz, 1.0));
  VSOutput o;
  o.pos = mul(ubo.cascade_view_proj, world);
  o.uv = float2(v.uv[0], v.uv[1]);
  return o;
}

  [shader("fragment")] void fragMaskMain(VSOutput input) {
  ShadowUbo ubo = *push.ubo;
  if (ubo.alpha_cutoff > 0.0 && ubo.albedo_tex != 0xffffffffu) {
    float4 albedo =
      hierro_texture(ubo.albedo_tex).Sample(hierro_sampler(ubo.albedo_samp), input.uv);
    if (albedo.a < ubo.alpha_cutoff) {
      discard;
    }
  }
}
