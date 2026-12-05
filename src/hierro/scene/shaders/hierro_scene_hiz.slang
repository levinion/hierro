#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct Push {
  uint src_tex;
  uint src_samp;
  int2 src_size;
  uint base;
};

[[vk::push_constant]]
Push push;

[shader("vertex")] FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

  [shader("fragment")] float4 fragMain(FullscreenVSOut input) :
  SV_Target {
  Texture2D<float4> source = hierro_texture(push.src_tex);
  const int2 origin = int2(input.pos.xy) * 2;
  float2 range = float2(1.0, 0.0);
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 2; ++x) {
      const int2 coord = origin + int2(x, y);
      if (coord.x < push.src_size.x && coord.y < push.src_size.y) {
        const float4 value = source.Load(int3(coord, 0));
        if (push.base != 0u) {
          range = float2(min(range.x, value.r), max(range.y, value.r));
        } else {
          range = float2(min(range.x, value.r), max(range.y, value.g));
        }
      }
    }
  }
  return float4(range, 0.0, 1.0);
}
