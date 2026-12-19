#include "bindless.slang"

struct Push {
  uint src_tex;
  uint src_samp;
  int src_width;
  int src_height;
  uint dst_storage[5];
};

[[vk::push_constant]]
Push push;

groupshared float2 hiz_tile0[16 * 16];
groupshared float2 hiz_tile1[8 * 8];
groupshared float2 hiz_tile2[4 * 4];
groupshared float2 hiz_tile3[2 * 2];

float2 reduce_range(float2 a, float2 b) {
  return float2(min(a.x, b.x), max(a.y, b.y));
}

float2 reduce_range4(float2 a, float2 b, float2 c, float2 d) {
  return reduce_range(reduce_range(a, b), reduce_range(c, d));
}

[shader("compute")]
[numthreads(16, 16, 1)]
void buildMain(
  uint3 group_id : SV_GroupID,
  uint3 local_id : SV_GroupThreadID
) {
  Texture2D<float4> depth = hierro_texture(push.src_tex);
  RWTexture2D<float4> dst0 = hierro_storage_image(push.dst_storage[0]);
  RWTexture2D<float4> dst1 = hierro_storage_image(push.dst_storage[1]);
  RWTexture2D<float4> dst2 = hierro_storage_image(push.dst_storage[2]);
  RWTexture2D<float4> dst3 = hierro_storage_image(push.dst_storage[3]);
  RWTexture2D<float4> dst4 = hierro_storage_image(push.dst_storage[4]);

  const int2 hiz0_size = int2(
    max(1, push.src_width / 2),
    max(1, push.src_height / 2)
  );
  const int2 hiz1_size = int2(
    max(1, push.src_width / 4),
    max(1, push.src_height / 4)
  );
  const int2 hiz2_size = int2(
    max(1, push.src_width / 8),
    max(1, push.src_height / 8)
  );
  const int2 hiz3_size = int2(
    max(1, push.src_width / 16),
    max(1, push.src_height / 16)
  );
  const int2 hiz4_size = int2(
    max(1, push.src_width / 32),
    max(1, push.src_height / 32)
  );

  const int2 global0 = int2(group_id.xy * 16u + local_id.xy);
  float2 range = float2(1.0, 0.0);
  const int2 origin = global0 * 2;
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 2; ++x) {
      const int2 coord = origin + int2(x, y);
      if (coord.x < push.src_width && coord.y < push.src_height) {
        const float value = depth.Load(int3(coord, 0)).r;
        range = reduce_range(range, float2(value, value));
      }
    }
  }
  hiz_tile0[local_id.y * 16u + local_id.x] = range;
  if (global0.x < hiz0_size.x && global0.y < hiz0_size.y) {
    dst0[uint2(global0)] = float4(range, 0.0, 1.0);
  }
  GroupMemoryBarrierWithGroupSync();

  if (local_id.x < 8u && local_id.y < 8u) {
    const uint src = local_id.y * 2u * 16u + local_id.x * 2u;
    const float2 value = reduce_range4(
      hiz_tile0[src],
      hiz_tile0[src + 1u],
      hiz_tile0[src + 16u],
      hiz_tile0[src + 17u]
    );
    hiz_tile1[local_id.y * 8u + local_id.x] = value;
    const int2 global1 = int2(group_id.xy * 8u + local_id.xy);
    if (global1.x < hiz1_size.x && global1.y < hiz1_size.y) {
      dst1[uint2(global1)] = float4(value, 0.0, 1.0);
    }
  }
  GroupMemoryBarrierWithGroupSync();

  if (local_id.x < 4u && local_id.y < 4u) {
    const uint src = local_id.y * 2u * 8u + local_id.x * 2u;
    const float2 value = reduce_range4(
      hiz_tile1[src],
      hiz_tile1[src + 1u],
      hiz_tile1[src + 8u],
      hiz_tile1[src + 9u]
    );
    hiz_tile2[local_id.y * 4u + local_id.x] = value;
    const int2 global2 = int2(group_id.xy * 4u + local_id.xy);
    if (global2.x < hiz2_size.x && global2.y < hiz2_size.y) {
      dst2[uint2(global2)] = float4(value, 0.0, 1.0);
    }
  }
  GroupMemoryBarrierWithGroupSync();

  if (local_id.x < 2u && local_id.y < 2u) {
    const uint src = local_id.y * 2u * 4u + local_id.x * 2u;
    const float2 value = reduce_range4(
      hiz_tile2[src],
      hiz_tile2[src + 1u],
      hiz_tile2[src + 4u],
      hiz_tile2[src + 5u]
    );
    hiz_tile3[local_id.y * 2u + local_id.x] = value;
    const int2 global3 = int2(group_id.xy * 2u + local_id.xy);
    if (global3.x < hiz3_size.x && global3.y < hiz3_size.y) {
      dst3[uint2(global3)] = float4(value, 0.0, 1.0);
    }
  }
  GroupMemoryBarrierWithGroupSync();

  if (local_id.x == 0u && local_id.y == 0u) {
    const float2 value = reduce_range4(
      hiz_tile3[0],
      hiz_tile3[1],
      hiz_tile3[2],
      hiz_tile3[3]
    );
    const int2 global4 = int2(group_id.xy);
    if (global4.x < hiz4_size.x && global4.y < hiz4_size.y) {
      dst4[uint2(global4)] = float4(value, 0.0, 1.0);
    }
  }
}

[shader("compute")]
[numthreads(8, 8, 1)]
void downsampleMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const int2 dst_size = int2(
    max(1, push.src_width / 2),
    max(1, push.src_height / 2)
  );
  const int2 pixel = int2(dispatch_id.xy);
  if (pixel.x >= dst_size.x || pixel.y >= dst_size.y) {
    return;
  }

  Texture2D<float4> source = hierro_texture(push.src_tex);
  RWTexture2D<float4> dst = hierro_storage_image(push.dst_storage[0]);
  float2 range = float2(1.0, 0.0);
  const int2 origin = pixel * 2;
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 2; ++x) {
      const int2 coord = origin + int2(x, y);
      if (coord.x < push.src_width && coord.y < push.src_height) {
        const float4 value = source.Load(int3(coord, 0));
        range = float2(min(range.x, value.r), max(range.y, value.g));
      }
    }
  }
  dst[dispatch_id.xy] = float4(range, 0.0, 1.0);
}
