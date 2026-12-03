struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct RayParams {
  Vertex* vertices;
  uint* indices;
  uint4 extent;
  float4 origin;
  float4 right;
  float4 up;
  float4 forward;
  float4 camera;
  float4 light; // area-light center.xyz, emitted radiance
};

[[vk::binding(0, 0)]] RaytracingAccelerationStructure scene;
[[vk::binding(1, 0)]] RWTexture2D<float4> output_image;
[[vk::push_constant]] RayParams params;

float3 position_of(Vertex vertex) {
  return float3(vertex.pos[0], vertex.pos[1], vertex.pos[2]);
}

float3 color_of(Vertex vertex) {
  return float3(vertex.color[0], vertex.color[1], vertex.color[2]);
}

float3 display_map(float3 radiance) {
  float3 mapped = radiance / (1.0 + radiance);
  return pow(saturate(mapped), 1.0 / 2.2);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void compMain(uint3 tid : SV_DispatchThreadID) {
  if (tid.x >= params.extent.x || tid.y >= params.extent.y) return;

  float2 ndc = (float2(tid.xy) + 0.5) / float2(params.extent.xy) * 2.0 - 1.0;
  ndc.y = -ndc.y;
  float3 direction = normalize(
    params.forward.xyz
    + params.right.xyz * ndc.x * params.camera.y * params.camera.x
    + params.up.xyz * ndc.y * params.camera.x
  );

  RayDesc ray;
  ray.Origin = params.origin.xyz;
  ray.Direction = direction;
  ray.TMin = 0.001;
  ray.TMax = params.camera.z;

  RayQuery<RAY_FLAG_NONE> query;
  query.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
  while (query.Proceed()) {}

  if (query.CommittedStatus() == COMMITTED_NOTHING) {
    output_image[tid.xy] = float4(0.012, 0.016, 0.024, 1.0);
    return;
  }

  // TLAS instance 1 is the visible rectangular area-light panel.
  if (query.CommittedInstanceID() == 1) {
    output_image[tid.xy] = float4(1.0, 1.0, 1.0, 1.0);
    return;
  }

  uint first_index = query.CommittedPrimitiveIndex() * 3;
  Vertex v0 = params.vertices[params.indices[first_index + 0]];
  Vertex v1 = params.vertices[params.indices[first_index + 1]];
  Vertex v2 = params.vertices[params.indices[first_index + 2]];
  float2 bary = query.CommittedTriangleBarycentrics();
  float3 albedo = color_of(v0) * (1.0 - bary.x - bary.y)
    + color_of(v1) * bary.x + color_of(v2) * bary.y;
  float3 p0 = position_of(v0);
  float3 p1 = position_of(v1);
  float3 p2 = position_of(v2);
  float3 normal = normalize(cross(p1 - p0, p2 - p0));
  if (dot(normal, direction) > 0.0) normal = -normal;

  float3 hit_position = ray.Origin + direction * query.CommittedRayT();
  // Integrate a 16-sample 4x4 grid over the rectangular ceiling emitter.
  // The source normal points down into the Cornell box.
  const float2 light_size = float2(0.5, 0.28);
  const float light_area = light_size.x * light_size.y;
  const uint light_sample_count = 16;
  float3 direct = 0.0;
  float3 light_color = float3(1.0, 0.97, 0.92);
  for (uint sample_index = 0; sample_index < light_sample_count; ++sample_index) {
    uint sample_x = sample_index % 4;
    uint sample_y = sample_index / 4;
    float2 sample_uv = (float2(sample_x, sample_y) + 0.5) / float2(4.0, 4.0) - 0.5;
    float3 sample_position = params.light.xyz
      + float3(sample_uv.x * light_size.x, sample_uv.y * light_size.y, 0.0);
    float3 to_light = sample_position - hit_position;
    float light_distance = length(to_light);
    float3 light_direction = to_light / max(light_distance, 1e-4);
    float n_dot_l = max(dot(normal, light_direction), 0.0);
    float emitter_cosine = max(light_direction.z, 0.0);
    if (n_dot_l <= 0.0 || emitter_cosine <= 0.0) continue;

    RayDesc shadow_ray;
    shadow_ray.Origin = hit_position + normal * 0.002;
    shadow_ray.Direction = light_direction;
    shadow_ray.TMin = 0.001;
    shadow_ray.TMax = max(light_distance - 0.004, 0.001);
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> shadow_query;
    shadow_query.TraceRayInline(scene, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0x1, shadow_ray);
    while (shadow_query.Proceed()) {}
    if (shadow_query.CommittedStatus() == COMMITTED_NOTHING) {
      direct += albedo * light_color * params.light.w * light_area
        * n_dot_l * emitter_cosine
        / (3.141593 * light_sample_count * max(light_distance * light_distance, 1e-4));
    }
  }

  // Approximate red/green wall bounce without a full multi-bounce renderer.
  float side_facing = smoothstep(0.75, 0.95, abs(normal.x));
  float red_bounce = side_facing * saturate(1.0 - abs(hit_position.x + 1.0) / 0.6);
  float green_bounce = side_facing * saturate(1.0 - abs(hit_position.x - 1.5) / 0.9);
  float3 ambient_light = float3(0.1, 0.1, 0.1)
    + red_bounce * float3(0.9, 0.04, 0.02)
    + green_bounce * float3(0.025, 0.18, 0.035);
  if (normal.z < -0.9) ambient_light += float3(0.3, 0.3, 0.3);
  float3 ambient = albedo * ambient_light;
  output_image[tid.xy] = float4(display_map(ambient + direct), 1.0);
}
