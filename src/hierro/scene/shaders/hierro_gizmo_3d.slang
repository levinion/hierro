#include "bindless.slang"

struct Gizmo3dVertex {
  float3 position;
  float pad;
  float4 color;
};

struct Gizmo3dFrameUbo {
  float4x4 view_proj;
};

struct Push {
  Gizmo3dVertex* vertices;
  Gizmo3dFrameUbo* frame;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float4 color : TEXCOORD0;
};

[shader("vertex")] VSOut vertMain(uint vertex_id : SV_VertexID) {
  const Gizmo3dVertex vertex = push.vertices[vertex_id];
  VSOut output;
  output.pos = mul(push.frame->view_proj, float4(vertex.position, 1.0));
  output.color = vertex.color;
  return output;
}

  [shader("fragment")] float4 fragMain(VSOut input) :
  SV_Target {
  return input.color;
}
