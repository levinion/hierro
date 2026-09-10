// Minimal graphics shader for the headless smoke test: a fullscreen
// triangle in solid red, no resources bound, no push data needed.
struct VSOut {
  float4 pos : SV_Position;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  VSOut o;
  float2 uv = float2((vid << 1) & 2, vid & 2);
  o.pos = float4(uv * 2 - 1, 0, 1);
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut i) : SV_Target {
  return float4(1, 0, 0, 1);
}
