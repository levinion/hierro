#include "bindless.slang"
#include "hierro_scene_sky.slang"
#include "hierro_scene_screen.slang"

struct TonemapPush {
  uint scene_tex;
  uint scene_samp;
  uint bloom_tex;
  uint bloom_samp;
  float exposure;
  float bloom_intensity;
  float has_bloom;
  float pad0;
};

[[vk::push_constant]]
TonemapPush push;



[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

[shader("fragment")]
float4 fragMain(FullscreenVSOut input) : SV_Target {
  const float3 scene = hierro_texture(push.scene_tex)
                         .Sample(hierro_sampler(push.scene_samp), input.uv)
                         .rgb;
  float3 hdr = scene;
  if (push.has_bloom > 0.5) {
    const float3 bloom = hierro_texture(push.bloom_tex)
                           .Sample(hierro_sampler(push.bloom_samp), input.uv)
                           .rgb;
    hdr += bloom * push.bloom_intensity;
  }
  return float4(aces_filmic(hdr * push.exposure), 1.0);
}
