// Shared CPU-independent path-tracing core. The hardware and software wrappers
// provide trace_closest()/trace_any_hit(); everything else is identical.
#include "hierro_scene_sky.slang"
#include "hierro_scene_lights.slang"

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

struct RayTraceUbo {
  float4x4 inv_view_proj;
  float4x4 view;
  float4 camera_pos;
  float4 camera_params; // near, far, aspect, tan_half_fov
  float4 sun_direction; // xyz direction to sun, w angular radius
  float4 sun_color;
  float4 sky_zenith;
  float4 sky_horizon;
  float4 ground_color;
  float4 params; // max_bounces, spp, accum_frames, history_valid
  float4 params1; // frame, width, height, local_light_count
  LocalLightData local_lights[256];
};

struct RtPush {
  RtInstanceGpuData* instances;
  BvhNode* tlas_nodes;
  uint* tlas_instance_indices;
  uint tlas_descriptor;
  uint instance_count;
  uint total_triangles;
  uint history_tex;
  uint history_samp;
  uint output_image;
  RayTraceUbo* ubo;
};

[[vk::push_constant]]
RtPush push;

struct Hit {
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

Hit trace_closest(float3 origin, float3 direction, float t_min, float t_max);
bool trace_any_hit(float3 origin, float3 direction, float t_min, float t_max);

struct Rng {
  uint state;

  [mutating] float next() {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    word = (word >> 22u) ^ word;
    return float(word) * (1.0 / 4294967295.0);
  }

    [mutating] float3 cosine_hemisphere(float3 normal) {
    const float r1 = next();
    const float r2 = next();
    const float phi = 6.28318530718 * r1;
    const float radial = sqrt(r2);
    const float z = sqrt(max(1.0 - r2, 0.0));
    float3 basis = abs(normal.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 tangent = normalize(cross(basis, normal));
    const float3 bitangent = cross(normal, tangent);
    return normalize(normal * z + tangent * cos(phi) * radial + bitangent * sin(phi) * radial);
  }
};

RtInstanceGpuData load_instance(uint index) {
  return push.instances[index];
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

float3 sun_direction_soft(inout Rng rng, float angular_radius) {
  const float3 sun = normalize(push.ubo->sun_direction.xyz);
  if (angular_radius <= 0.0001) {
    return sun;
  }
  float3 basis = abs(sun.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
  const float3 tangent = normalize(cross(basis, sun));
  const float3 bitangent = cross(sun, tangent);
  const float angle = rng.next() * 6.28318530718;
  const float radius = sqrt(rng.next()) * angular_radius;
  return normalize(sun + tangent * cos(angle) * radius + bitangent * sin(angle) * radius);
}

float3 eval_pbr(
  float3 albedo,
  float metallic,
  float roughness,
  float3 normal,
  float3 view_dir,
  float3 light_dir,
  float3 radiance
) {
  const float PI = 3.14159265359;
  const float ndotl = saturate(dot(normal, light_dir));
  if (ndotl <= 0.0) {
    return float3(0.0);
  }
  const float ndotv = saturate(dot(normal, view_dir)) + 0.0001;
  const float3 half_dir = normalize(view_dir + light_dir + float3(1e-5, 0.0, 0.0));
  const float ndoth = saturate(dot(normal, half_dir));
  const float hdotv = saturate(dot(half_dir, view_dir));
  const float3 f0 = lerp(float3(0.04), albedo, metallic);
  const float a = roughness * roughness;
  const float a2 = a * a;
  const float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
  const float distribution = a2 / (PI * denom * denom);
  const float k = (roughness + 1.0) * (roughness + 1.0) / 8.0;
  const float geometry = (ndotv / (ndotv * (1.0 - k) + k)) * (ndotl / (ndotl * (1.0 - k) + k));
  const float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - hdotv, 5.0);
  const float3 specular = (distribution * geometry * fresnel) / (4.0 * ndotv * ndotl + 0.0001);
  const float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * albedo / PI;
  return (diffuse + specular) * radiance * ndotl;
}

float point_attenuation(float distance, float range) {
  if (distance <= 0.0001 || range <= 0.0001) {
    return 0.0;
  }
  const float ratio = saturate(distance / range);
  const float window = pow(saturate(1.0 - pow(ratio, 4.0)), 2.0);
  return window / (distance * distance + 0.01);
}

struct Surface {
  float3 albedo;
  float metallic;
  float roughness;
  float3 normal;
  float alpha;
  bool valid;
};

Surface sample_surface(RtInstanceGpuData instance, Hit hit) {
  Surface surface;
  surface.albedo = instance.base_color.rgb;
  surface.metallic = instance.metallic;
  surface.roughness = instance.roughness;
  surface.normal =
    dot(hit.normal, hit.normal) > 1e-8 ? normalize(hit.normal) : float3(0.0, 1.0, 0.0);
  surface.alpha = 1.0;
  surface.valid = true;

  if (instance.has_albedo != 0u) {
    const float4 albedo = hierro_texture(instance.albedo_tex)
                            .SampleLevel(hierro_sampler(instance.albedo_samp), hit.uv, 0.0);
    surface.albedo = albedo.rgb;
    surface.alpha = albedo.a;
  }
  if (instance.emissive_alpha.a > 0.0 && surface.alpha < instance.emissive_alpha.a) {
    surface.valid = false;
  }
  if (instance.has_mr != 0u) {
    const float4 mr =
      hierro_texture(instance.mr_tex).SampleLevel(hierro_sampler(instance.mr_samp), hit.uv, 0.0);
    surface.roughness = clamp(mr.g * instance.roughness, 0.04, 1.0);
    surface.metallic = clamp(mr.b, 0.0, 1.0);
  }
  if (instance.has_normal != 0u) {
    const float3 tangent = dot(hit.tangent, hit.tangent) > 1e-8
      ? normalize(hit.tangent)
      : normalize(cross(
          abs(surface.normal.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0),
          surface.normal
        ));
    const float3 bitangent = cross(surface.normal, tangent) * sign(hit.handedness);
    const float3 sampled = hierro_texture(instance.normal_tex)
                             .SampleLevel(hierro_sampler(instance.normal_samp), hit.uv, 0.0)
                             .xyz
        * 2.0
      - 1.0;
    const float3 mapped = tangent * sampled.x + bitangent * sampled.y + surface.normal * sampled.z;
    const float3 blended = lerp(surface.normal, mapped, instance.normal_scale);
    surface.normal = dot(blended, blended) > 1e-8 ? normalize(blended) : surface.normal;
  }
  return surface;
}

float3 trace_path(float3 origin, float3 direction, inout Rng rng) {
  const RayTraceUbo ubo = *push.ubo;
  const uint max_bounces = (uint)clamp(ubo.params.x, 1.0, 4.0);
  float3 throughput = float3(1.0);
  float3 radiance = float3(0.0);
  float3 ray_origin = origin;
  float3 ray_direction = normalize(direction);
  const float3 sun_dir = normalize(ubo.sun_direction.xyz);

  for (uint bounce = 0u; bounce < max_bounces; ++bounce) {
    Hit hit;
    bool found = false;
    for (uint attempt = 0u; attempt < 4u; ++attempt) {
      hit = trace_closest(ray_origin, ray_direction, 0.001, 1.0e30);
      if (!hit.hit) {
        break;
      }
      const RtInstanceGpuData instance = load_instance(hit.instance);
      const Surface surface = sample_surface(instance, hit);
      if (surface.valid) {
        found = true;
        break;
      }
      ray_origin = hit.position + ray_direction * 0.0005;
    }
    if (!found) {
      radiance += throughput
        * sample_sky_radiance(
                    ray_direction,
                    0.0,
                    ubo.sky_zenith.rgb,
                    ubo.sky_horizon.rgb,
                    ubo.ground_color.rgb,
                    sun_dir,
                    ubo.sun_color.rgb
        );
      break;
    }

    const RtInstanceGpuData instance = load_instance(hit.instance);
    const Surface surface = sample_surface(instance, hit);
    const float3 view_dir = -ray_direction;
    const float3 geometric_normal =
      dot(hit.normal, hit.normal) > 1e-8 ? normalize(hit.normal) : surface.normal;
    const float3 position = hit.position + geometric_normal * 0.03;

    const float3 soft_sun = sun_direction_soft(rng, ubo.sun_direction.w);
    if (dot(surface.normal, soft_sun) > 0.0 && !trace_any_hit(position, soft_sun, 0.02, 1.0e30)) {
      radiance += throughput
        * eval_pbr(surface.albedo,
                   surface.metallic,
                   surface.roughness,
                   surface.normal,
                   view_dir,
                   soft_sun,
                   ubo.sun_color.rgb);
    }

    const uint light_count = (uint)clamp(ubo.params1.w, 0.0, 256.0);
    for (uint light = 0u; light < light_count; ++light) {
      const float3 to_light = ubo.local_lights[light].position_range.xyz - position;
      const float distance = length(to_light);
      const float range = ubo.local_lights[light].position_range.w;
      if (distance >= range || distance <= 0.0001) {
        continue;
      }
      const float3 light_dir = to_light / distance;
      if (
        dot(surface.normal, light_dir) <= 0.0
        || trace_any_hit(position, light_dir, 0.02, distance - 0.02)
      ) {
        continue;
      }
      float3 light_color = ubo.local_lights[light].color_intensity.rgb
        * ubo.local_lights[light].color_intensity.w * point_attenuation(distance, range);
      if (ubo.local_lights[light].type_outer_pad.x > 0.5) {
        const float cone = smoothstep(
          ubo.local_lights[light].type_outer_pad.y,
          ubo.local_lights[light].direction_inner.w,
          dot(-light_dir, normalize(ubo.local_lights[light].direction_inner.xyz))
        );
        light_color *= cone;
      }
      radiance += throughput
        * eval_pbr(surface.albedo,
                   surface.metallic,
                   surface.roughness,
                   surface.normal,
                   view_dir,
                   light_dir,
                   light_color);
    }

    radiance += throughput * instance.emissive_alpha.rgb;
    if (bounce + 1u >= max_bounces) {
      break;
    }

    const float3 f0 = lerp(float3(0.04), surface.albedo, surface.metallic);
    const float ndotv = saturate(dot(surface.normal, view_dir));
    const float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - ndotv, 5.0);
    const float spec_probability = saturate(dot(fresnel, float3(0.333333)));
    if (rng.next() < spec_probability) {
      ray_direction = reflect(ray_direction, surface.normal);
      throughput *= fresnel / max(spec_probability, 0.15);
    } else {
      ray_direction = rng.cosine_hemisphere(surface.normal);
      throughput *= surface.albedo * (1.0 - surface.metallic) / max(1.0 - spec_probability, 0.05);
    }
    throughput = min(throughput, float3(2.0));
    if (max(throughput.x, max(throughput.y, throughput.z)) < 0.001) {
      break;
    }
    ray_origin = position;
  }
  return radiance;
}

[shader("compute")][numthreads(8, 8, 1)] void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  const RayTraceUbo ubo = *push.ubo;
  const uint width = (uint)max(ubo.params1.y, 1.0);
  const uint height = (uint)max(ubo.params1.z, 1.0);
  if (dispatch_id.x >= width || dispatch_id.y >= height) {
    return;
  }
  const uint2 pixel = dispatch_id.xy;
  const uint spp = (uint)clamp(ubo.params.y, 1.0, 4.0);
  const float frame = ubo.params1.x;
  const uint history_valid = ubo.params.w > 0.5 ? 1u : 0u;
  const float accum_frames = max(ubo.params.z, 1.0);

  float3 radiance = float3(0.0);
  for (uint sample_index = 0u; sample_index < spp; ++sample_index) {
    Rng rng;
    rng.state =
      pixel.x * 1973u + pixel.y * 9277u + uint(frame) * 26699u + sample_index * 6151u + 1u;
    const float2 jitter = float2(rng.next(), rng.next()) - 0.5;
    const float2 uv = (float2(pixel) + 0.5 + jitter) / float2(width, height);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
    const float4 near_clip = mul(ubo.inv_view_proj, float4(ndc, 0.0, 1.0));
    const float4 far_clip = mul(ubo.inv_view_proj, float4(ndc, 1.0, 1.0));
    const float3 near_world = near_clip.xyz / near_clip.w;
    const float3 far_world = far_clip.xyz / far_clip.w;
    radiance += trace_path(near_world, normalize(far_world - near_world), rng);
  }
  radiance /= float(spp);

  if (history_valid != 0u && accum_frames > 1.0) {
    const float3 history = hierro_texture(push.history_tex)
                             .SampleLevel(
                               hierro_sampler(push.history_samp),
                               (float2(pixel) + 0.5) / float2(width, height),
                               0.0
                             )
                             .rgb;
    radiance = lerp(history, radiance, 1.0 / accum_frames);
  }
  radiance = clamp(radiance, float3(0.0), float3(16.0));
  hierro_storage_image(push.output_image)[pixel] = float4(radiance, 1.0);
}
