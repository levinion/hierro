#include "bindless.slang"

struct DrawIndirectCommand {
  uint vertex_count;
  uint instance_count;
  uint first_vertex;
  uint first_instance;
};

struct HiZObjectGpu {
  float4 aabb_min;
  float4 aabb_max;
  uint index_count;
  uint flags;
  uint pad0;
  uint pad1;
};

struct HiZCullUbo {
  float4x4 view_proj;
  float4 screen; // full width, height, 1/width, 1/height
  float4 camera_pos;
  uint4 params; // object_count, history_valid, phase, 0
};

struct Push {
  HiZObjectGpu* objects;
  DrawIndirectCommand* commands;
  uint* phase1_visible;
  uint* stats;
  HiZCullUbo* ubo;
  uint hiz_tex[6];
  uint hiz_samp[6];
};

[[vk::push_constant]]
Push push;

static const uint kHiZLevels = 6u;
static const int kHiZMaxCoverageTexels = 12;

bool camera_inside_aabb(HiZObjectGpu object, float3 camera_pos) {
  const float3 minimum = object.aabb_min.xyz;
  const float3 maximum = object.aabb_max.xyz;
  const float margin = 0.02;
  return all(camera_pos >= minimum - margin) && all(camera_pos <= maximum + margin);
}

bool aabb_occluded(uint id) {
  const HiZObjectGpu object = push.objects[id];
  if ((object.flags & 1u) == 0u) {
    return false;
  }
  const HiZCullUbo ubo = *push.ubo;
  if (ubo.params.y == 0u) {
    return false;
  }
  if (camera_inside_aabb(object, ubo.camera_pos.xyz)) {
    return false;
  }

  float2 rect_min = float2(1e20, 1e20);
  float2 rect_max = float2(-1e20, -1e20);
  float min_z = 1e20;
  for (uint corner = 0u; corner < 8u; ++corner) {
    const float3 point = float3(
      (corner & 1u) != 0u ? object.aabb_max.x : object.aabb_min.x,
      (corner & 2u) != 0u ? object.aabb_max.y : object.aabb_min.y,
      (corner & 4u) != 0u ? object.aabb_max.z : object.aabb_min.z
    );
    const float4 clip = mul(ubo.view_proj, float4(point, 1.0));
    // Near-plane crossing and corners behind the eye are conservatively visible.
    if (clip.w <= 0.0001) {
      return false;
    }
    const float3 ndc = clip.xyz / clip.w;
    if (ndc.z < 0.0) {
      return false;
    }
    min_z = min(min_z, ndc.z);
    const float2 uv = ndc.xy * 0.5 + 0.5;
    rect_min = min(rect_min, uv);
    rect_max = max(rect_max, uv);
  }
  if (rect_max.x < 0.0 || rect_min.x > 1.0 || rect_max.y < 0.0 || rect_min.y > 1.0) {
    return false;
  }

  // hiz.0 is half resolution, so footprint starts in hiz.0 pixels. Walk to
  // the first level where the projected rectangle is at most 2x2 texels.
  const float2 rect_pixels = (rect_max - rect_min) * ubo.screen.xy * 0.5;
  float footprint = max(rect_pixels.x, rect_pixels.y);
  uint mip = 0u;
  while (mip + 1u < kHiZLevels && footprint > 2.0) {
    footprint *= 0.5;
    ++mip;
  }

  const uint divisor = 2u << mip;
  const float2 hiz_size =
    float2(max(1u, uint(ubo.screen.x) / divisor), max(1u, uint(ubo.screen.y) / divisor));
  const float2 uv_min = clamp(rect_min, 0.0, 1.0);
  const float2 uv_max = clamp(rect_max, 0.0, 1.0);
  const int2 max_coord = int2(hiz_size) - 1;
  const int2 coord_min = clamp(int2(floor(uv_min * hiz_size)), int2(0), max_coord);
  const int2 coord_max = clamp(int2(ceil(uv_max * hiz_size) - 1.0), coord_min, max_coord);
  if (
    coord_max.x - coord_min.x + 1 > kHiZMaxCoverageTexels
    || coord_max.y - coord_min.y + 1 > kHiZMaxCoverageTexels
  ) {
    return false;
  }

  Texture2D<float4> hiz = hierro_texture(push.hiz_tex[mip]);
  float occluder_z = 0.0;
  for (int y = coord_min.y; y <= coord_max.y; ++y) {
    for (int x = coord_min.x; x <= coord_max.x; ++x) {
      occluder_z = max(occluder_z, hiz.Load(int3(x, y, 0)).g);
    }
  }
  return min_z > occluder_z + 0.0001;
}

[numthreads(64, 1, 1)][shader("compute")] void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const uint id = dispatch_id.x;
  const uint object_count = push.ubo->params.x;
  if (id >= object_count) {
    return;
  }
  const uint phase = push.ubo->params.z;
  DrawIndirectCommand command;
  command.vertex_count = 0u;
  command.instance_count = 0u;
  command.first_vertex = 0u;
  command.first_instance = 0u;
  const HiZObjectGpu object = push.objects[id];
  if (phase == 1u) {
    bool visible = true;
    if (object.index_count > 0u) {
      visible = !aabb_occluded(id);
      if (!visible) {
        InterlockedAdd(push.stats[0], 1u);
      }
      InterlockedAdd(push.stats[3], 1u);
    }
    command.vertex_count = object.index_count;
    command.instance_count = visible ? 1u : 0u;
    push.commands[id] = command;
    push.phase1_visible[id] = visible ? 1u : 0u;
  } else {
    if (object.index_count > 0u && push.phase1_visible[id] == 0u) {
      const bool visible = !aabb_occluded(id);
      command.vertex_count = object.index_count;
      command.instance_count = visible ? 1u : 0u;
      if (visible) {
        InterlockedAdd(push.stats[1], 1u);
      } else {
        InterlockedAdd(push.stats[2], 1u);
      }
    }
    push.commands[id] = command;
  }
}

  [numthreads(1, 1, 1)][shader("compute")] void resetMain(uint3 dispatch_id : SV_DispatchThreadID) {
  for (uint i = 0u; i < 4u; ++i) {
    push.stats[i] = 0u;
  }
}
