#include "bindless.slang"

struct DrawIndirectCommand {
  uint vertex_count;
  uint instance_count;
  uint first_vertex;
  uint first_instance;
};

struct GpuCullObject {
  float4 aabb_min;
  float4 aabb_max;
  float4 sphere_center_radius;
  uint index_count;
  uint bucket; // 0 opaque, 1 mask, 2 skip/transparent
  uint layers_mask;
  uint flags; // bit 0 bounds valid, bit 1 casts shadows
};

struct GpuCullUbo {
  float4x4 view_proj;
  float4 frustum_planes[6];
  float4 screen; // full width, height, 1/width, 1/height
  float4 camera_pos;
  uint4 params; // object_count, camera_layers, mode, history_valid
  uint4 extra;
};

struct Push {
  GpuCullObject* objects;
  DrawIndirectCommand* opaque_commands;
  DrawIndirectCommand* mask_commands;
  uint* counts;
  uint* visibility;
  uint* stats;
  GpuCullUbo* ubo;
  uint max_commands;
  uint clear_commands;
  uint reset_stats;
  uint flags; // bit 0: report culling stats
  uint hiz_tex[6];
  uint hiz_samp[6];
};

[[vk::push_constant]]
Push push;

static const uint kHiZLevels = 6u;
static const int kHiZMaxCoverageTexels = 12;

bool camera_inside_aabb(GpuCullObject object, float3 camera_pos) {
  const float3 minimum = object.aabb_min.xyz;
  const float3 maximum = object.aabb_max.xyz;
  const float margin = 0.02;
  return all(camera_pos >= minimum - margin) && all(camera_pos <= maximum + margin);
}

bool sphere_in_frustum(GpuCullObject object, GpuCullUbo ubo) {
  if ((object.flags & 1u) == 0u) {
    return true;
  }
  const float3 center = object.sphere_center_radius.xyz;
  const float radius = object.sphere_center_radius.w;
  for (uint i = 0u; i < 6u; ++i) {
    const float4 plane = ubo.frustum_planes[i];
    if (dot(plane.xyz, center) + plane.w < -radius) {
      return false;
    }
  }
  return true;
}

bool aabb_occluded(uint id) {
  const GpuCullObject object = push.objects[id];
  if ((object.flags & 1u) == 0u) {
    return false;
  }
  const GpuCullUbo ubo = *push.ubo;
  if (ubo.params.w == 0u) {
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

void emit_command(uint id, GpuCullObject object, bool phase2, bool record_stats) {
  DrawIndirectCommand command;
  command.vertex_count = object.index_count;
  command.instance_count = 1u;
  command.first_vertex = 0u;
  command.first_instance = id;
  uint slot = 0u;
  if (object.bucket == 0u) {
    InterlockedAdd(push.counts[0], 1u, slot);
    push.opaque_commands[slot] = command;
    if (record_stats && (push.flags & 1u) != 0u) {
      if (phase2) {
        InterlockedAdd(push.stats[6], 1u);
      } else {
        InterlockedAdd(push.stats[4], 1u);
      }
    }
  } else {
    InterlockedAdd(push.counts[1], 1u, slot);
    push.mask_commands[slot] = command;
    if (record_stats && (push.flags & 1u) != 0u) {
      if (phase2) {
        InterlockedAdd(push.stats[7], 1u);
      } else {
        InterlockedAdd(push.stats[5], 1u);
      }
    }
  }
}

[numthreads(64, 1, 1)][shader("compute")] void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const uint id = dispatch_id.x;
  const GpuCullUbo ubo = *push.ubo;
  if (id >= ubo.params.x) {
    return;
  }
  const GpuCullObject object = push.objects[id];
  if (object.index_count == 0u || object.bucket > 1u) {
    if (ubo.params.z != 3u) {
      push.visibility[id] = 0u;
    }
    return;
  }

  const uint mode = ubo.params.z;
  if (mode == 3u) {
    if ((object.flags & 2u) == 0u || !sphere_in_frustum(object, ubo)) {
      return;
    }
    emit_command(id, object, false, false);
    return;
  }

  if ((object.layers_mask & ubo.params.y) == 0u) {
    push.visibility[id] = 0u;
    return;
  }
  if (!sphere_in_frustum(object, ubo)) {
    push.visibility[id] = 0u;
    return;
  }

  const bool report_stats = (push.flags & 1u) != 0u;
  if (mode == 2u) {
    if (push.visibility[id] != 2u) {
      return;
    }
    if (aabb_occluded(id)) {
      if (report_stats) {
        InterlockedAdd(push.stats[2], 1u);
      }
      return;
    }
    if (report_stats) {
      InterlockedAdd(push.stats[1], 1u);
    }
    push.visibility[id] = 1u;
    emit_command(id, object, true, true);
    return;
  }

  if (report_stats) {
    InterlockedAdd(push.stats[3], 1u);
  }
  if (mode == 1u && aabb_occluded(id)) {
    if (report_stats) {
      InterlockedAdd(push.stats[0], 1u);
    }
    push.visibility[id] = 2u;
    return;
  }
  push.visibility[id] = 1u;
  emit_command(id, object, false, true);
}

[numthreads(64, 1, 1)][shader("compute")] void resetMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const uint tid = dispatch_id.x;
  if (tid == 0u) {
    push.counts[0] = 0u;
    push.counts[1] = 0u;
    if (push.reset_stats != 0u) {
      for (uint i = 0u; i < 16u; ++i) {
        push.stats[i] = 0u;
      }
    }
  }
  if (tid < push.clear_commands && tid < push.max_commands) {
    DrawIndirectCommand zero;
    zero.vertex_count = 0u;
    zero.instance_count = 0u;
    zero.first_vertex = 0u;
    zero.first_instance = 0u;
    push.opaque_commands[tid] = zero;
    push.mask_commands[tid] = zero;
  }
}
