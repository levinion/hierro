struct Material2dFrameUbo {
  float4x4 view_proj;
  float4 viewport_time;
};

struct Material2dPush {
  Material2dFrameUbo* frame;
  float4* material;
  float4 params;
  float2 size;
  float2 pad;
};

[[vk::push_constant]]
Material2dPush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 local_uv : TEXCOORD0;
};

[shader("vertex")] VSOut vertMain(uint vertex_id : SV_VertexID) {
  const uint corner = vertex_id % 6u;
  float2 local = float2(0.0, 0.0);
  if (corner == 1u) {
    local = float2(1.0, 0.0);
  } else if (corner == 2u || corner == 4u) {
    local = float2(1.0, 1.0);
  } else if (corner == 5u) {
    local = float2(0.0, 1.0);
  }
  VSOut output;
  if (push.params.w > 0.5) {
    output.pos = float4(local * 2.0 - 1.0, 0.0, 1.0);
  } else {
    const float2 world = push.params.xy + (local - 0.5) * push.size;
    output.pos = mul(push.frame->view_proj, float4(world, 0.0, 1.0));
  }
  output.local_uv = local;
  return output;
}

  [shader("fragment")] float4 fragMain(VSOut input) :
  SV_Target {
  return *push.material;
}
