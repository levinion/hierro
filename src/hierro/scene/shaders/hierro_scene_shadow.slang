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
};

struct Push {
  Vertex* verts;
  uint* indices;
  ShadowUbo* ubo;
};

[[vk::push_constant]]
Push push;

[shader("vertex")]
float4 vertMain(uint vid : SV_VertexID) : SV_Position {
  Vertex v = push.verts[push.indices[vid]];
  ShadowUbo ubo = *push.ubo;
  float4 world = mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  return mul(ubo.cascade_view_proj, world);
}
