#include "bindless.slang"

struct CopyPush {
  uint src_tex;
  uint src_samp;
  uint dst_image;
  uint width;
  uint height;
  uint pad0;
};

[[vk::push_constant]]
CopyPush push;

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  if (dispatch_id.x >= push.width || dispatch_id.y >= push.height) {
    return;
  }
  const float4 color = hierro_texture(push.src_tex)
                         .SampleLevel(hierro_sampler(push.src_samp), (float2(dispatch_id.xy) + 0.5)
                           / float2(push.width, push.height), 0.0);
  hierro_storage_image(push.dst_image)[dispatch_id.xy] = color;
}
