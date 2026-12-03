// Scene extractor test: draws a triangle through device addresses with a
// per-draw model/view/projection UBO and a flat base color.
struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct UBO {
  float4x4 model;
  float4x4 view;
  float4x4 proj;
};

struct Push {
  Vertex* verts;
  uint* indices;
  UBO* ubo;
  float4 base_color;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  UBO ubo = *push.ubo;
  VSOut o;
  o.pos = mul(ubo.proj, mul(ubo.view, mul(ubo.model, float4(v.pos[0], v.pos[1], v.pos[2], 1.0))));
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  return push.base_color;
}
