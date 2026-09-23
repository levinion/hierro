// Read a non-base mip from a Texture::load() image through a compute pass.
struct Push {
  uint src_img;
  uint dst_img;
  uint2 dim;
};

[[vk::push_constant]]
Push push;

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= push.dim.x || tid.y >= push.dim.y) {
    return;
  }
  Texture2D<float4> src = (DescriptorHandle<Texture2D<float4>>)push.src_img;
  RWTexture2D<float4> dst = (DescriptorHandle<RWTexture2D<float4>>)push.dst_img;
  // The test JPEG is 512x512; mip 1 is 256x256. Cover several areas.
  dst[tid.xy] = src.Load(int3(int2(tid.xy) * 32, 1));
}
