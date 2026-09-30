// Draws at depth 0.5. A previously stored 0.25 depth must reject the fragment.
struct VSOut {
  float4 pos : SV_Position;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2 - 1, 0.5, 1.0);
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  return float4(0.0, 1.0, 0.0, 1.0);
}
