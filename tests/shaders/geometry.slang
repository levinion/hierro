// Reads the uploaded Geometry buffers through their device addresses.
// Scalar arrays match the packed CPU Vertex without requiring scalarBlockLayout.
struct Vertex {
  float pos[3];
  float color[3];
  float tex_coord[2];
  float normal[3];
  float tangent[4];
};

struct Push {
  Vertex* verts;
  uint* indices;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float3 color;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  Vertex v = push.verts[push.indices[vid]];
  VSOut o;
  o.pos = float4(v.pos[0], v.pos[1], v.pos[2], 1.0);
  o.color = float3(v.color[0], v.color[1], v.color[2]);
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  return float4(input.color, 1.0);
}
