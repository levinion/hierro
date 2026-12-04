#include "bindless.slang"

struct Push {
  uint src_tex;
  uint src_samp;
  int2 src_size;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  o.uv = uv;
  return o;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  Texture2D<float4> source = hierro_texture(push.src_tex);
  const int2 base = int2(input.pos.xy) * 2;
  float minimum = 1.0;
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 2; ++x) {
      const int2 coord = base + int2(x, y);
      if (coord.x < push.src_size.x && coord.y < push.src_size.y) {
        minimum = min(minimum, source.Load(int3(coord, 0)).r);
      }
    }
  }
  return float4(minimum, 0.0, 0.0, 1.0);
}
