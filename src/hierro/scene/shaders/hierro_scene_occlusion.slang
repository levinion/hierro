#include "bindless.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct Push {
  Vertex* verts;
  uint* indices;
  float4x4 mvp;
};

[[vk::push_constant]]
Push push;

[shader("vertex")]
float4 vertMain(uint vid : SV_VertexID) : SV_Position {
  const Vertex vertex = push.verts[push.indices[vid]];
  return mul(push.mvp, float4(vertex.pos[0], vertex.pos[1], vertex.pos[2], 1.0));
}
