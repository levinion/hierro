#include "bindless.slang"

struct UiVertex {
  float2 pos;
  float2 uv;
  uint color;
};

struct UiPush {
  UiVertex* verts;
  uint* indices;
  float2 screen_size;
  uint texture;
  uint sampler;
  uint flags;
  int vertex_offset;
};

[[vk::push_constant]]
UiPush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : COLOR0;
};

float4 unpack_color(uint packed) {
  float4 color = float4(
    float(packed & 0xffu),
    float((packed >> 8) & 0xffu),
    float((packed >> 16) & 0xffu),
    float((packed >> 24) & 0xffu)
  ) / 255.0;
  color.rgb = pow(color.rgb, float3(2.2, 2.2, 2.2));
  return color;
}

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const int vertex_index = int(push.indices[vid]) + push.vertex_offset;
  const UiVertex vertex = push.verts[vertex_index];
  VSOut output;
  output.pos = float4(
    (vertex.pos.x / push.screen_size.x) * 2.0 - 1.0,
    (vertex.pos.y / push.screen_size.y) * 2.0 - 1.0,
    0.0,
    1.0
  );
  output.uv = vertex.uv;
  output.color = unpack_color(vertex.color);
  return output;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  float4 color = input.color;
  if (push.texture != 0xffffffffu) {
    color *= hierro_texture(push.texture).Sample(hierro_sampler(push.sampler), input.uv);
  }
  return color;
}
