#include "bindless.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_rt_types.slang"

struct RtFallbackUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4 camera_pos;
  float4 params0; // max_distance, frame, enabled, debug_mask
  float4 params1; // trace_shadows, normal_available, max_roughness, is_ssgi
  float4 sun_dir;
  float4 sun_color;
  float4 background_color;
  float4 screen; // inv_half_width, inv_half_height, near_plane, far_plane
  float4 params2; // x=max trace steps
  uint env_cubemap_tex;
  uint env_cubemap_sampler;
  float env_max_mip;
  float env_intensity;
  float4 env_rotation; // x = cos(rot), y = sin(rot)
};

struct RtFallbackPush {
  RtTraceScene trace;
  uint raw_tex;
  uint raw_samp;
  uint depth_tex;
  uint depth_samp;
  uint normal_tex;
  uint normal_samp;
  uint output_image;
  uint pad0;
  RtFallbackUbo* ubo;
};

[[vk::push_constant]]
RtFallbackPush push;

float3 fallback_albedo(RtInstanceGpuData instance, RtHit hit) {
  float3 albedo = instance.base_color.rgb;
  if (instance.has_albedo != 0u) {
    albedo *= hierro_texture(instance.albedo_tex)
                .SampleLevel(hierro_sampler(instance.albedo_samp), hit.uv, 0.0)
                .rgb;
  }
  return albedo;
}

float3 shade_fallback_hit(RtFallbackUbo ubo, RtHit hit, float3 view_dir, float max_distance) {
  const RtInstanceGpuData instance = load_instance(push.trace, hit.instance);
  const float3 albedo = fallback_albedo(instance, hit);
  const float3 normal = normalize(hit.normal);
  const float3 sun_dir = normalize(ubo.sun_dir.xyz);
  const float ndotl = saturate(dot(normal, sun_dir));
  float visibility = 1.0;
  if (ubo.params1.x > 0.5 && ndotl > 0.0) {
    visibility = trace_any_hit(
                   push.trace,
                   hit.position + normal * 0.02,
                   sun_dir,
                   0.02,
                   max_distance,
                   uint(ubo.params2.x)
                 )
      ? 0.0
      : 1.0;
  }
  const float3 sun = albedo * (1.0 / 3.14159265359) * ubo.sun_color.rgb * ndotl * visibility;
  const float3 ambient = albedo * ubo.background_color.rgb * 0.08;
  (void)view_dir;
  return sun + ambient + instance.emissive_alpha.rgb;
}

float3 sample_sky_direction(RtFallbackUbo ubo, float3 direction, float roughness) {
  (void)roughness;
  if (ubo.env_cubemap_tex == 0xffffffffu) {
    return ubo.background_color.rgb;
  }
  const float c = ubo.env_rotation.x;
  const float s = ubo.env_rotation.y;
  const float3 rotated = float3(
    c * direction.x + s * direction.z,
    direction.y,
    -s * direction.x + c * direction.z
  );
  return hierro_texture_cube(ubo.env_cubemap_tex)
           .SampleLevel(hierro_sampler(ubo.env_cubemap_sampler), rotated, 0.0)
           .rgb
    * ubo.env_intensity;
}

float3 ssgi_direction(float2 pixel, float frame, float3 normal) {
  const float random = ign(pixel, frame);
  const float angle = random * 6.28318530718;
  const float radial = sqrt(random);
  const float z = sqrt(max(1.0 - random, 0.0));
  const float3 basis = abs(normal.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
  const float3 tangent = normalize(cross(basis, normal));
  const float3 bitangent = cross(normal, tangent);
  return normalize(normal * z + tangent * cos(angle) * radial + bitangent * sin(angle) * radial);
}

[numthreads(8, 8, 1)][shader("compute")] void compMain(uint3 dispatch_id : SV_DispatchThreadID) {
  RWTexture2D<float4> output = hierro_storage_image(push.output_image);
  uint width = 1u;
  uint height = 1u;
  output.GetDimensions(width, height);
  if (dispatch_id.x >= width || dispatch_id.y >= height) {
    return;
  }
  const RtFallbackUbo ubo = *push.ubo;
  const float2 uv = (float2(dispatch_id.xy) + 0.5) / float2(width, height);
  const float4 raw =
    hierro_texture(push.raw_tex).SampleLevel(hierro_sampler(push.raw_samp), uv, 0.0);
  const float depth =
    hierro_texture(push.depth_tex).SampleLevel(hierro_sampler(push.depth_samp), uv, 0.0).r;
  const bool debug_mask = ubo.params0.w > 0.5;
  const bool is_ssgi = ubo.params1.w > 0.5;
  if (ubo.params0.z < 0.5) {
    output[dispatch_id.xy] = raw;
    return;
  }
  if (depth >= 0.99999) {
    output[dispatch_id.xy] = debug_mask ? float4(0.0, 0.2, 1.0, 1.0) : raw;
    return;
  }
  const float raw_alpha_threshold = is_ssgi ? 0.5 : 0.99;
  if (raw.a >= raw_alpha_threshold) {
    output[dispatch_id.xy] = debug_mask ? float4(0.1, 1.0, 0.1, 1.0) : raw;
    return;
  }

  float3 normal = float3(0.0, 1.0, 0.0);
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.y > 0.5) {
    const float4 normal_roughness =
      hierro_texture(push.normal_tex).SampleLevel(hierro_sampler(push.normal_samp), uv, 0.0);
    normal = normalize(normal_roughness.xyz);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
  } else {
    normal = reconstruct_depth_normal(
      hierro_texture(push.depth_tex),
      hierro_sampler(push.depth_samp),
      ubo.inv_view_proj,
      uv,
      ubo.screen.xy,
      ubo.camera_pos.xyz
    );
  }
  if (!is_ssgi && roughness > ubo.params1.z) {
    output[dispatch_id.xy] = raw;
    return;
  }

  const float3 world = reconstruct_world(ubo.inv_view_proj, uv, depth);
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world);
  float3 direction;
  if (is_ssgi) {
    direction = ssgi_direction(float2(dispatch_id.xy), ubo.params0.y, normal);
  } else {
    direction = reflect(-view_dir, normal);
  }

  const RtHit hit = trace_closest(
    push.trace,
    world + normal * 0.02,
    direction,
    0.0,
    ubo.params0.x,
    uint(ubo.params2.x)
  );
  float3 result = float3(0.0);
  if (hit.hit) {
    result = shade_fallback_hit(ubo, hit, view_dir, ubo.params0.x);
    if (debug_mask) {
      output[dispatch_id.xy] = float4(1.0, 0.45, 0.05, 1.0);
      return;
    }
  } else {
    result = sample_sky_direction(ubo, direction, is_ssgi ? 1.0 : roughness);
    if (debug_mask) {
      output[dispatch_id.xy] = float4(0.0, 0.2, 1.0, 1.0);
      return;
    }
  }

  const float blend = saturate(raw.a);
  output[dispatch_id.xy] = float4(lerp(result, raw.rgb, blend), 1.0);
}
