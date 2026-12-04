#include "bindless.slang"

struct TraceUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4 camera_pos;
  float4 params0; // max_distance, thickness, max_roughness, frame
  float4 params1; // normal_available, enable_ssr, enable_ssgi, max_steps
  float4 screen;  // inv_full_width, inv_full_height, near_plane, far_plane
};

struct Push {
  uint color_tex;
  uint color_samp;
  uint depth_tex;
  uint depth_samp;
  uint hiz0_tex;
  uint hiz0_samp;
  uint hiz1_tex;
  uint hiz1_samp;
  uint hiz2_tex;
  uint hiz2_samp;
  uint hiz3_tex;
  uint hiz3_samp;
  uint normal_tex;
  uint normal_samp;
  TraceUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
};

struct TraceOut {
  float4 ssr : SV_Target0;
  float4 ssgi : SV_Target1;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID) {
  const float2 uv = float2((vid << 1) & 2, vid & 2);
  VSOut o;
  o.pos = float4(uv * 2.0 - 1.0, 0.0, 1.0);
  o.uv = uv;
  return o;
}

float ign(float2 pixel, float frame) {
  return frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y
    + frame * 0.61803398875));
}

float sample_depth(float2 uv) {
  return hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), uv).r;
}

float3 reconstruct_world(float2 uv, float depth) {
  TraceUbo ubo = *push.ubo;
  const float2 ndc = float2(uv.x * 2.0 - 1.0, uv.y * 2.0 - 1.0);
  const float4 world = mul(ubo.inv_view_proj, float4(ndc, depth, 1.0));
  return world.xyz / world.w;
}

float3 depth_normal(float2 uv) {
  const float2 texel = push.ubo->screen.xy;
  const float depth = sample_depth(uv);
  const float3 center = reconstruct_world(uv, depth);
  const float3 dx = reconstruct_world(uv + float2(texel.x, 0.0), sample_depth(uv + float2(texel.x, 0.0))) - center;
  const float3 dy = reconstruct_world(uv + float2(0.0, texel.y), sample_depth(uv + float2(0.0, texel.y))) - center;
  float3 normal = normalize(cross(dx, dy));
  if (dot(normal, push.ubo->camera_pos.xyz - center) < 0.0) {
    normal = -normal;
  }
  return normal;
}

float linearize_depth(float depth, float near_plane, float far_plane) {
  return (near_plane * far_plane)
    / max(far_plane - depth * (far_plane - near_plane), 1e-5);
}

struct Hit {
  float3 color;
  float2 uv;
  bool hit;
};

Hit trace_ray(float3 origin, float3 direction, float jitter) {
  const TraceUbo ubo = *push.ubo;
  const float max_distance = max(ubo.params0.x, 0.01);
  const uint steps = (uint)clamp(ubo.params1.w, 1.0, 48.0);
  const float thickness = max(ubo.params0.y, 0.01);
  const float near_plane = ubo.screen.z;
  const float far_plane = ubo.screen.w;
  Texture2D<float4> color_texture = hierro_texture(push.color_tex);
  Texture2D<float4> hiz0 = hierro_texture(push.hiz0_tex);
  Hit result = { float3(0.0, 0.0, 0.0), float2(0.0, 0.0), false };

  const float epsilon = 0.0001;
  const float4 start_clip = mul(ubo.view_proj, float4(origin, 1.0));
  if (start_clip.w <= epsilon) {
    return result;
  }
  const float4 unclipped_end_clip = mul(
    ubo.view_proj,
    float4(origin + direction * max_distance, 1.0)
  );
  float end_t = max_distance;
  float4 end_clip = unclipped_end_clip;
  if (end_clip.w <= epsilon) {
    const float denominator = start_clip.w - end_clip.w;
    const float clip_fraction = clamp(
      (start_clip.w - epsilon) / max(denominator, 1e-5),
      0.0,
      1.0
    );
    end_t *= clip_fraction;
    end_clip = mul(ubo.view_proj, float4(origin + direction * end_t, 1.0));
  }
  if (end_clip.w <= epsilon) {
    return result;
  }

  const float2 start_uv = start_clip.xy / start_clip.w * 0.5 + 0.5;
  float2 end_uv = end_clip.xy / end_clip.w * 0.5 + 0.5;
  if (
    start_uv.x < 0.0 || start_uv.x > 1.0
    || start_uv.y < 0.0 || start_uv.y > 1.0
  ) {
    return result;
  }
  const float start_z = start_clip.z / start_clip.w;
  float end_z = end_clip.z / end_clip.w;

  // Keep the screen-space segment inside the viewport so the available steps
  // cover the visible reflection range instead of exiting on the first sample.
  const float2 uv_delta = end_uv - start_uv;
  float max_fraction = 1.0;
  if (abs(uv_delta.x) > 1e-6) {
    const float boundary = uv_delta.x > 0.0 ? 1.0 : 0.0;
    max_fraction = min(max_fraction, (boundary - start_uv.x) / uv_delta.x);
  }
  if (abs(uv_delta.y) > 1e-6) {
    const float boundary = uv_delta.y > 0.0 ? 1.0 : 0.0;
    max_fraction = min(max_fraction, (boundary - start_uv.y) / uv_delta.y);
  }
  max_fraction = clamp(max_fraction, 0.0, 1.0);
  end_uv = start_uv + uv_delta * max_fraction;
  end_z = lerp(start_z, end_z, max_fraction);

  float previous_t = 0.0;
  float hit_t = 0.0;
  bool found = false;
  float previous_ray_linear = linearize_depth(start_z, near_plane, far_plane);
  float previous_scene_linear = previous_ray_linear;
  for (uint i = 0u; i < steps; ++i) {
    const float t = clamp(
      (float(i) + 0.5 + jitter) / float(steps),
      0.0,
      0.9999
    );
    const float2 uv = lerp(start_uv, end_uv, t);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
      break;
    }
    const float ray_depth = lerp(start_z, end_z, t);
    const float scene_depth = hiz0.Sample(hierro_sampler(push.hiz0_samp), uv).r;
    if (scene_depth >= 0.99999) {
      previous_t = t;
      continue;
    }
    const float linear_ray = linearize_depth(ray_depth, near_plane, far_plane);
    const float linear_scene = linearize_depth(scene_depth, near_plane, far_plane);
    // A depth-sign crossing catches thin surfaces between sparse screen steps.
    const bool crossed = previous_ray_linear <= previous_scene_linear
      && linear_ray > linear_scene;
    if (
      linear_ray > linear_scene
      && ((linear_ray - linear_scene) < thickness || crossed)
    ) {
      found = true;
      hit_t = t;
      break;
    }
    previous_t = t;
    previous_ray_linear = linear_ray;
    previous_scene_linear = linear_scene;
  }
  if (!found) {
    return result;
  }

  float low = previous_t;
  float high = hit_t;
  for (int refine = 0; refine < 3; ++refine) {
    const float middle = (low + high) * 0.5;
    const float2 uv = lerp(start_uv, end_uv, middle);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
      break;
    }
    const float scene_depth = hiz0.Sample(hierro_sampler(push.hiz0_samp), uv).r;
    if (scene_depth >= 0.99999) {
      low = middle;
      continue;
    }
    const float ray_depth = lerp(start_z, end_z, middle);
    const float linear_ray = linearize_depth(ray_depth, near_plane, far_plane);
    const float linear_scene = linearize_depth(scene_depth, near_plane, far_plane);
    if (linear_ray > linear_scene) {
      high = middle;
    } else {
      low = middle;
    }
  }

  const float2 hit_uv = lerp(start_uv, end_uv, high);
  if (hit_uv.x < 0.0 || hit_uv.x > 1.0 || hit_uv.y < 0.0 || hit_uv.y > 1.0) {
    return result;
  }
  result.color = color_texture.Sample(hierro_sampler(push.color_samp), hit_uv).rgb;
  result.uv = hit_uv;
  result.hit = true;
  return result;
}

[shader("fragment")]
TraceOut fragMain(VSOut input) : SV_Target {
  TraceOut output;
  output.ssr = float4(0.0, 0.0, 0.0, 0.0);
  output.ssgi = float4(0.0, 0.0, 0.0, 0.0);
  const TraceUbo ubo = *push.ubo;
  const float depth = sample_depth(input.uv);
  if (depth >= 0.99999) {
    return output;
  }
  const float3 world_pos = reconstruct_world(input.uv, depth);
  const float3 view_dir = normalize(ubo.camera_pos.xyz - world_pos);
  float3 normal;
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.x > 0.5) {
    const float4 normal_roughness =
      hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
    normal = normalize(normal_roughness.xyz);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
  } else {
    normal = depth_normal(input.uv);
  }
  const float2 pixel = input.pos.xy;
  const float random = ign(pixel, ubo.params0.w);
  const float3 basis = abs(normal.y) < 0.95 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
  const float3 tangent = normalize(cross(basis, normal));
  const float3 bitangent = cross(normal, tangent);
  const float angle = random * 6.28318530718;
  const float hemisphere_z = sqrt(max(1.0 - random, 0.0));
  const float radial = sqrt(random);
  const float3 hemisphere =
    normalize(normal * hemisphere_z + tangent * cos(angle) * radial
      + bitangent * sin(angle) * radial);

  if (ubo.params1.y > 0.5 && roughness <= ubo.params0.z) {
    const float3 reflection = reflect(-view_dir, normal);
    const float3 ray_dir = normalize(lerp(reflection, hemisphere, roughness * 0.5));
    const Hit hit = trace_ray(world_pos + normal * 0.02, ray_dir, random);
    if (hit.hit) {
      const float2 edge = smoothstep(float2(0.0, 0.0), float2(0.08, 0.08), hit.uv)
        * smoothstep(float2(0.0, 0.0), float2(0.08, 0.08), 1.0 - hit.uv);
      output.ssr = float4(hit.color, edge.x * edge.y);
    }
  }
  if (ubo.params1.z > 0.5) {
    const Hit hit = trace_ray(world_pos + normal * 0.02, hemisphere, random);
    if (hit.hit) {
      output.ssgi = float4(hit.color, 1.0);
    }
  }
  return output;
}
