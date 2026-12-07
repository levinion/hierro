#include "bindless.slang"

struct Effects3dFrameUbo {
  float4x4 view_proj;
  float4 camera_right;
  float4 camera_up;
  float4 camera_pos;
  float4 viewport;
};

struct Ribbon3dVertex {
  float3 position;
  float pad0;
  float4 color;
  float2 uv;
  float2 pad1;
};

struct Push {
  Ribbon3dVertex* vertices;
  Effects3dFrameUbo* frame;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float4 color : TEXCOORD0;
  float2 uv : TEXCOORD1;
};

[shader("vertex")] VSOut vertMain(uint vertex_id : SV_VertexID) {
  const Ribbon3dVertex vertex = push.vertices[vertex_id];
  VSOut output;
  output.pos = mul(push.frame->view_proj, float4(vertex.position, 1.0));
  output.color = vertex.color;
  output.uv = vertex.uv;
  return output;
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  const float edge_distance = abs(input.uv.y - 0.5) * 2.0;
  const float edge = 1.0 - smoothstep(0.72, 1.0, edge_distance);
  const float core = 1.0 - smoothstep(0.0, 0.6, edge_distance);
  const float3 rgb = input.color.rgb + input.color.rgb * core * 0.7;
  const float alpha = input.color.a * edge;
  if (alpha < 0.002) {
    discard;
  }
  return float4(rgb, alpha);
}
