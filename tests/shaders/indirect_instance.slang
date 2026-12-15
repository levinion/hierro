struct InstanceData {
  float4 rect; // xy = center in NDC, zw = half extent
  float4 color;
};

struct Push {
  InstanceData* instances;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  nointerpolation uint draw_id : TEXCOORD0;
};

float2 corner_for(uint vid) {
  if (vid == 0u) {
    return float2(-1.0, -1.0);
  }
  if (vid == 1u) {
    return float2(1.0, -1.0);
  }
  if (vid == 2u) {
    return float2(1.0, 1.0);
  }
  if (vid == 3u) {
    return float2(-1.0, -1.0);
  }
  if (vid == 4u) {
    return float2(1.0, 1.0);
  }
  return float2(-1.0, 1.0);
}

[shader("vertex")] VSOut
vertMain(uint vid : SV_VertexID, uint base_instance : SV_StartInstanceLocation) {
  const InstanceData data = push.instances[base_instance];
  const float2 local = corner_for(vid);
  VSOut o;
  o.pos = float4(local * data.rect.zw + data.rect.xy, 0.0, 1.0);
  o.draw_id = base_instance;
  return o;
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  const InstanceData data = push.instances[input.draw_id];
  return float4(data.color.rgb, 1.0);
}
