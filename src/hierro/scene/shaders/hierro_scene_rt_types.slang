#pragma once

// CPU-independent ray-tracing scene records and vertex loaders. This header
// deliberately has no descriptor or backend dependency.
struct BvhNode {
  float3 aabb_min;
  uint left_or_first;
  float3 aabb_max;
  uint tri_count;
};

struct RtInstanceGpuData {
  float4x4 model;
  float4x4 inv_model;
  float4x4 normal_matrix;
  float4 base_color;
  float4 emissive_alpha;
  float* verts;
  uint* indices;
  BvhNode* blas_nodes;
  uint* blas_tri_indices;
  float metallic;
  float roughness;
  float normal_scale;
  uint has_albedo;
  uint albedo_tex;
  uint albedo_samp;
  uint has_mr;
  uint mr_tex;
  uint mr_samp;
  uint has_normal;
  uint normal_tex;
  uint normal_samp;
};

struct RtTraceScene {
  RtInstanceGpuData* instances;
  BvhNode* tlas_nodes;
  uint* tlas_instance_indices;
  uint tlas_descriptor;
  uint instance_count;
};

struct RtHit {
  float t;
  float3 position;
  float3 normal;
  float3 tangent;
  float handedness;
  float2 uv;
  uint instance;
  uint primitive;
  bool hit;
};

RtInstanceGpuData load_instance(RtTraceScene scene, uint index) {
  return scene.instances[index];
}

float3 load_vertex_position(RtInstanceGpuData instance, uint vertex_index) {
  float* values = instance.verts + vertex_index * 15u;
  return float3(values[0], values[1], values[2]);
}

float2 load_vertex_uv(RtInstanceGpuData instance, uint vertex_index) {
  float* values = instance.verts + vertex_index * 15u;
  return float2(values[6], values[7]);
}

float3 load_vertex_normal(RtInstanceGpuData instance, uint vertex_index) {
  float* values = instance.verts + vertex_index * 15u;
  return float3(values[8], values[9], values[10]);
}

float4 load_vertex_tangent(RtInstanceGpuData instance, uint vertex_index) {
  float* values = instance.verts + vertex_index * 15u;
  return float4(values[11], values[12], values[13], values[14]);
}

RtHit trace_closest(
  RtTraceScene scene,
  float3 origin,
  float3 direction,
  float t_min,
  float t_max,
  uint max_steps
);
bool trace_any_hit(
  RtTraceScene scene,
  float3 origin,
  float3 direction,
  float t_min,
  float t_max,
  uint max_steps
);
