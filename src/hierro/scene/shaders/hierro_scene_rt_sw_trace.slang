#include "hierro_scene_rt_types.slang"

bool aabb_hit(
  float3 origin,
  float3 direction,
  float3 aabb_min,
  float3 aabb_max,
  float t_min,
  float t_max,
  inout float best
) {
  const float3 safe_direction = max(abs(direction), float3(1e-8)) * sign(direction + 1e-20);
  const float3 inv_direction = 1.0 / safe_direction;
  const float3 t0 = (aabb_min - origin) * inv_direction;
  const float3 t1 = (aabb_max - origin) * inv_direction;
  const float3 near = min(t0, t1);
  const float3 far = max(t0, t1);
  const float enter = max(max(near.x, near.y), near.z);
  const float exit = min(min(far.x, far.y), far.z);
  if (enter > exit || exit < t_min || enter > t_max) {
    return false;
  }
  best = max(enter, t_min);
  return true;
}

RtHit trace_closest(RtTraceScene scene, float3 origin, float3 direction, float t_min, float t_max) {
  RtHit result;
  result.t = t_max;
  result.position = float3(0.0);
  result.normal = float3(0.0, 1.0, 0.0);
  result.tangent = float3(1.0, 0.0, 0.0);
  result.handedness = 1.0;
  result.uv = float2(0.0);
  result.instance = 0xffffffffu;
  result.primitive = 0xffffffffu;
  result.hit = false;
  if (scene.instance_count == 0u) {
    return result;
  }

  BvhNode* top_nodes = scene.tlas_nodes;
  uint* top_indices = scene.tlas_instance_indices;
  uint stack[64];
  uint stack_size = 1u;
  stack[0] = 0u;
  float closest = t_max;

  while (stack_size > 0u) {
    const uint node_index = stack[--stack_size];
    const BvhNode node = top_nodes[node_index];
    float node_t = 0.0;
    if (!aabb_hit(origin, direction, node.aabb_min, node.aabb_max, t_min, closest, node_t)) {
      continue;
    }
    if (node.tri_count > 0u) {
      for (uint i = 0u; i < node.tri_count; ++i) {
        const uint instance_index = top_indices[node.left_or_first + i];
        const RtInstanceGpuData instance = load_instance(scene, instance_index);
        const float3 local_origin = mul(instance.inv_model, float4(origin, 1.0)).xyz;
        const float3 local_direction = mul(instance.inv_model, float4(direction, 0.0)).xyz;
        BvhNode* local_nodes = instance.blas_nodes;
        uint* local_tri_indices = instance.blas_tri_indices;
        uint local_stack[64];
        uint local_stack_size = 1u;
        local_stack[0] = 0u;
        while (local_stack_size > 0u) {
          const uint local_index = local_stack[--local_stack_size];
          const BvhNode local_node = local_nodes[local_index];
          float local_t = 0.0;
          if (!aabb_hit(
                local_origin,
                local_direction,
                local_node.aabb_min,
                local_node.aabb_max,
                t_min,
                closest,
                local_t
              )) {
            continue;
          }
          if (local_node.tri_count == 0u) {
            if (local_stack_size + 2u < 64u) {
              local_stack[local_stack_size++] = local_node.left_or_first;
              local_stack[local_stack_size++] = local_node.left_or_first + 1u;
            }
            continue;
          }
          uint* indices = instance.indices;
          for (uint t = 0u; t < local_node.tri_count; ++t) {
            const uint triangle = local_tri_indices[local_node.left_or_first + t];
            const uint i0 = indices[triangle * 3u];
            const uint i1 = indices[triangle * 3u + 1u];
            const uint i2 = indices[triangle * 3u + 2u];
            const float3 p0 = load_vertex_position(instance, i0);
            const float3 p1 = load_vertex_position(instance, i1);
            const float3 p2 = load_vertex_position(instance, i2);
            const float3 e1 = p1 - p0;
            const float3 e2 = p2 - p0;
            const float3 p = cross(local_direction, e2);
            const float det = dot(e1, p);
            if (abs(det) < 1e-8) {
              continue;
            }
            const float inv_det = 1.0 / det;
            const float3 tv = local_origin - p0;
            const float u = dot(tv, p) * inv_det;
            if (u < 0.0 || u > 1.0) {
              continue;
            }
            const float3 q = cross(tv, e1);
            const float v = dot(local_direction, q) * inv_det;
            if (v < 0.0 || u + v > 1.0) {
              continue;
            }
            const float distance = dot(e2, q) * inv_det;
            if (distance < t_min || distance >= closest) {
              continue;
            }
            closest = distance;
            result.hit = true;
            result.t = distance;
            result.instance = instance_index;
            result.primitive = triangle;
            result.position = origin + direction * distance;
            result.uv = load_vertex_uv(instance, i0) * (1.0 - u - v)
              + load_vertex_uv(instance, i1) * u + load_vertex_uv(instance, i2) * v;
            const float3 local_normal = normalize(
              load_vertex_normal(instance, i0) * (1.0 - u - v)
              + load_vertex_normal(instance, i1) * u + load_vertex_normal(instance, i2) * v
            );
            result.normal = normalize(mul(instance.normal_matrix, float4(local_normal, 0.0)).xyz);
            const float4 local_tangent = load_vertex_tangent(instance, i0) * (1.0 - u - v)
              + load_vertex_tangent(instance, i1) * u + load_vertex_tangent(instance, i2) * v;
            result.tangent =
              normalize(mul(instance.normal_matrix, float4(local_tangent.xyz, 0.0)).xyz);
            result.handedness = local_tangent.w;
          }
        }
      }
    } else if (stack_size + 2u < 64u) {
      stack[stack_size++] = node.left_or_first;
      stack[stack_size++] = node.left_or_first + 1u;
    }
  }
  return result;
}

bool trace_any_hit(RtTraceScene scene, float3 origin, float3 direction, float t_min, float t_max) {
  if (scene.instance_count == 0u) {
    return false;
  }
  BvhNode* top_nodes = scene.tlas_nodes;
  uint* top_indices = scene.tlas_instance_indices;
  uint stack[64];
  uint stack_size = 1u;
  stack[0] = 0u;
  while (stack_size > 0u) {
    const uint node_index = stack[--stack_size];
    const BvhNode node = top_nodes[node_index];
    float node_t = 0.0;
    if (!aabb_hit(origin, direction, node.aabb_min, node.aabb_max, t_min, t_max, node_t)) {
      continue;
    }
    if (node.tri_count > 0u) {
      for (uint i = 0u; i < node.tri_count; ++i) {
        const uint instance_index = top_indices[node.left_or_first + i];
        const RtInstanceGpuData instance = load_instance(scene, instance_index);
        const float3 local_origin = mul(instance.inv_model, float4(origin, 1.0)).xyz;
        const float3 local_direction = mul(instance.inv_model, float4(direction, 0.0)).xyz;
        BvhNode* local_nodes = instance.blas_nodes;
        uint* local_tri_indices = instance.blas_tri_indices;
        uint local_stack[64];
        uint local_stack_size = 1u;
        local_stack[0] = 0u;
        while (local_stack_size > 0u) {
          const uint local_index = local_stack[--local_stack_size];
          const BvhNode local_node = local_nodes[local_index];
          float local_t = 0.0;
          if (!aabb_hit(
                local_origin,
                local_direction,
                local_node.aabb_min,
                local_node.aabb_max,
                t_min,
                t_max,
                local_t
              )) {
            continue;
          }
          if (local_node.tri_count == 0u) {
            if (local_stack_size + 2u < 64u) {
              local_stack[local_stack_size++] = local_node.left_or_first;
              local_stack[local_stack_size++] = local_node.left_or_first + 1u;
            }
            continue;
          }
          uint* indices = instance.indices;
          for (uint t = 0u; t < local_node.tri_count; ++t) {
            const uint triangle = local_tri_indices[local_node.left_or_first + t];
            const uint i0 = indices[triangle * 3u];
            const uint i1 = indices[triangle * 3u + 1u];
            const uint i2 = indices[triangle * 3u + 2u];
            const float3 p0 = load_vertex_position(instance, i0);
            const float3 p1 = load_vertex_position(instance, i1);
            const float3 p2 = load_vertex_position(instance, i2);
            const float3 e1 = p1 - p0;
            const float3 e2 = p2 - p0;
            const float3 p = cross(local_direction, e2);
            const float det = dot(e1, p);
            if (abs(det) < 1e-8) {
              continue;
            }
            const float inv_det = 1.0 / det;
            const float3 tv = local_origin - p0;
            const float u = dot(tv, p) * inv_det;
            if (u < 0.0 || u > 1.0) {
              continue;
            }
            const float3 q = cross(tv, e1);
            const float v = dot(local_direction, q) * inv_det;
            if (v < 0.0 || u + v > 1.0) {
              continue;
            }
            const float distance = dot(e2, q) * inv_det;
            if (distance >= t_min && distance <= t_max) {
              return true;
            }
          }
        }
      }
    } else if (stack_size + 2u < 64u) {
      stack[stack_size++] = node.left_or_first;
      stack[stack_size++] = node.left_or_first + 1u;
    }
  }
  return false;
}
