#include "hierro_scene_lights.slang"

struct ClusterComputeUbo {
  float4x4 inv_proj;
  float4x4 view;
  float z_scale;
  float z_bias;
  uint light_count;
  uint pad0;
};

struct Push {
  LocalLightData* lights;
  ClusterGrid* cluster_grid;
  uint* light_indices;
  ClusterComputeUbo* ubo;
};

[[vk::push_constant]]
Push push;

static const uint kLocalSize = 4u;

float3 view_position_from_ndc(ClusterComputeUbo ubo, float2 ndc, float depth) {
  const float4 projected = mul(ubo.inv_proj, float4(ndc, depth, 1.0));
  return projected.xyz / max(abs(projected.w), 1e-5) * sign(projected.w);
}

float3 closest_point_on_aabb(float3 point, float3 aabb_min, float3 aabb_max) {
  return clamp(point, aabb_min, aabb_max);
}

[numthreads(kLocalSize, kLocalSize, 1)][shader("compute")] void
compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const uint cx = dispatch_id.x;
  const uint cy = dispatch_id.y;
  const uint cz = dispatch_id.z;
  if (cx >= kClusterGridX || cy >= kClusterGridY || cz >= kClusterGridZ) {
    return;
  }
  const uint cluster_index = (cz * kClusterGridY + cy) * kClusterGridX + cx;
  const float2 ndc_min =
    float2(float(cx) / float(kClusterGridX), float(cy) / float(kClusterGridY)) * 2.0 - 1.0;
  const float2 ndc_max =
    float2(float(cx + 1u) / float(kClusterGridX), float(cy + 1u) / float(kClusterGridY)) * 2.0
    - 1.0;
  const float z_near = exp((float(cz) - push.ubo->z_bias) / push.ubo->z_scale);
  const float z_far = exp((float(cz + 1u) - push.ubo->z_bias) / push.ubo->z_scale);

  float3 aabb_min = float3(1e20, 1e20, 1e20);
  float3 aabb_max = float3(-1e20, -1e20, -1e20);
  const float2 corners[4] = {
    float2(ndc_min.x, ndc_min.y),
    float2(ndc_max.x, ndc_min.y),
    float2(ndc_min.x, ndc_max.y),
    float2(ndc_max.x, ndc_max.y),
  };
  for (uint i = 0u; i < 4u; ++i) {
    const float2 ndc = corners[i];
    const float3 near_pos = view_position_from_ndc(*push.ubo, ndc, 0.0);
    const float3 far_pos = view_position_from_ndc(*push.ubo, ndc, 1.0);
    aabb_min = min(aabb_min, min(near_pos, far_pos));
    aabb_max = max(aabb_max, max(near_pos, far_pos));
  }
  // Vulkan's inverse projection already produces the view-space z range, but
  // clamp the frustum slice to the logarithmic near/far planes as a guard.
  aabb_min.z = min(aabb_min.z, -z_far);
  aabb_max.z = max(aabb_max.z, -z_near);

  uint count = 0u;
  const uint light_count = min(push.ubo->light_count, 256u);
  for (uint i = 0u; i < light_count && count < kClusterMaxLights; ++i) {
    const LocalLightData light = push.lights[i];
    const float3 light_view = mul(push.ubo->view, float4(light.position_range.xyz, 1.0)).xyz;
    const float3 closest = closest_point_on_aabb(light_view, aabb_min, aabb_max);
    const float3 delta = light_view - closest;
    if (dot(delta, delta) <= light.position_range.w * light.position_range.w) {
      push.light_indices[cluster_index * kClusterMaxLights + count] = i;
      ++count;
    }
  }
  ClusterGrid cell;
  cell.offset = cluster_index * kClusterMaxLights;
  cell.count = count;
  push.cluster_grid[cluster_index] = cell;
}
