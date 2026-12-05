#include "bindless_rt.slang"
#include "hierro_scene_rt_types.slang"

RtHit trace_closest(
  RtTraceScene scene,
  float3 origin,
  float3 direction,
  float t_min,
  float t_max,
  uint max_steps
) {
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
  RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
  RayDesc ray;
  ray.Origin = origin;
  ray.Direction = direction;
  ray.TMin = t_min;
  ray.TMax = t_max;
  query.TraceRayInline(hierro_tlas(scene.tlas_descriptor), RAY_FLAG_NONE, 0xff, ray);
  while (query.Proceed()) {}
  if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
    return result;
  }
  const uint instance_index = query.CommittedInstanceID();
  const uint triangle = query.CommittedPrimitiveIndex();
  const RtInstanceGpuData instance = load_instance(scene, instance_index);
  const float2 bary = query.CommittedTriangleBarycentrics();
  const float w = 1.0 - bary.x - bary.y;
  uint* indices = instance.indices;
  const uint i0 = indices[triangle * 3u];
  const uint i1 = indices[triangle * 3u + 1u];
  const uint i2 = indices[triangle * 3u + 2u];
  result.hit = true;
  result.t = query.CommittedRayT();
  result.position = origin + direction * result.t;
  result.instance = instance_index;
  result.primitive = triangle;
  result.uv = load_vertex_uv(instance, i0) * w + load_vertex_uv(instance, i1) * bary.x
    + load_vertex_uv(instance, i2) * bary.y;
  const float3 local_normal = normalize(
    load_vertex_normal(instance, i0) * w + load_vertex_normal(instance, i1) * bary.x
    + load_vertex_normal(instance, i2) * bary.y
  );
  result.normal = normalize(mul(instance.normal_matrix, float4(local_normal, 0.0)).xyz);
  const float4 local_tangent = load_vertex_tangent(instance, i0) * w
    + load_vertex_tangent(instance, i1) * bary.x + load_vertex_tangent(instance, i2) * bary.y;
  result.tangent = normalize(mul(instance.normal_matrix, float4(local_tangent.xyz, 0.0)).xyz);
  result.handedness = local_tangent.w;
  return result;
}

bool trace_any_hit(
  RtTraceScene scene,
  float3 origin,
  float3 direction,
  float t_min,
  float t_max,
  uint max_steps
) {
  if (scene.instance_count == 0u) {
    return false;
  }
  RayQuery<RAY_FLAG_CULL_NON_OPAQUE> query;
  RayDesc ray;
  ray.Origin = origin;
  ray.Direction = direction;
  ray.TMin = t_min;
  ray.TMax = t_max;
  query.TraceRayInline(hierro_tlas(scene.tlas_descriptor), RAY_FLAG_NONE, 0xff, ray);
  while (query.Proceed()) {
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
      return true;
    }
  }
  return false;
}
