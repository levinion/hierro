struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct CustomMaterialFrameUbo {
  float4x4 view;
  float4x4 proj;
  float4 camera_pos;
};

struct UnlitMaterialData {
  float4 base_color;
};

struct CustomMaterialPush {
  float4x4 model;
  CustomMaterialFrameUbo* frame_ubo;
  UnlitMaterialData* material_ubo;
};

struct CustomMaterialDrawPush {
  CustomMaterialPush material;
  Vertex* vertices;
  uint* indices;
};

[[vk::push_constant]]
CustomMaterialDrawPush push;

struct VSOutput {
  float4 pos : SV_Position;
};

[shader("vertex")] VSOutput vertMain(uint vertex_id : SV_VertexID) {
  const Vertex vertex = push.vertices[push.indices[vertex_id]];
  const CustomMaterialFrameUbo frame = *push.material.frame_ubo;
  VSOutput output;
  const float4 world =
    mul(push.material.model, float4(vertex.pos[0], vertex.pos[1], vertex.pos[2], 1.0));
  output.pos = mul(frame.proj, mul(frame.view, world));
  return output;
}

  [shader("fragment")] float4 fragMain(VSOutput input) :
  SV_Target {
  const UnlitMaterialData material = *push.material.material_ubo;
  return material.base_color;
}
