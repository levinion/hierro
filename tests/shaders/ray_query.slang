struct RayQueryRay {
  float3 origin;
  float t_min;
  float3 direction;
  float t_max;
};

struct RayQueryHit {
  float distance;
  uint instance_id;
  uint primitive_index;
  uint hit;
};

[[vk::binding(0, 0)]] RaytracingAccelerationStructure scene;
[[vk::binding(1, 0)]] StructuredBuffer<RayQueryRay> rays;
[[vk::binding(2, 0)]] RWStructuredBuffer<RayQueryHit> hits;
[[vk::push_constant]] uint ray_count;

[shader("compute")]
[numthreads(64, 1, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= ray_count) return;

  RayQueryRay input_ray = rays[tid.x];
  RayDesc ray;
  ray.Origin = input_ray.origin;
  ray.Direction = input_ray.direction;
  ray.TMin = input_ray.t_min;
  ray.TMax = input_ray.t_max;

  RayQuery<RAY_FLAG_NONE> query;
  query.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
  while (query.Proceed()) {}

  RayQueryHit hit;
  hit.hit = query.CommittedStatus() == COMMITTED_NOTHING ? 0 : 1;
  hit.distance = hit.hit != 0 ? query.CommittedRayT() : input_ray.t_max;
  hit.instance_id = hit.hit != 0 ? query.CommittedInstanceID() : 0xffffffff;
  hit.primitive_index = hit.hit != 0 ? query.CommittedPrimitiveIndex() : 0xffffffff;
  hits[tid.x] = hit;
}
