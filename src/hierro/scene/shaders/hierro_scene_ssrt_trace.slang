#include "bindless.slang"

struct TraceUbo {
  float4x4 inv_view_proj;
  float4x4 view_proj;
  float4 camera_pos;
  float4 params0; // max_distance, thickness, max_roughness, frame
  float4 params1; // normal_available, enable_ssr, enable_ssgi, max_steps
  float4 screen;  // inv_full_width, inv_full_height, 0, 0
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

struct Hit {
  float3 color;
  bool hit;
};

Hit trace_ray(float3 origin, float3 direction) {
  const TraceUbo ubo = *push.ubo;
  const float max_distance = max(ubo.params0.x, 0.01);
  const uint steps = (uint)clamp(ubo.params1.w, 1.0, 48.0);
  const float thickness = max(ubo.params0.y, 0.001);
  const float step_distance = max_distance / float(steps);
  Texture2D<float4> color_texture = hierro_texture(push.color_tex);
  Texture2D<float4> hiz0 = hierro_texture(push.hiz0_tex);
  Texture2D<float4> hiz1 = hierro_texture(push.hiz1_tex);
  Texture2D<float4> hiz2 = hierro_texture(push.hiz2_tex);
  Texture2D<float4> hiz3 = hierro_texture(push.hiz3_tex);
  Hit result = { float3(0.0, 0.0, 0.0), false };
  float previous_t = 0.0;
  float hit_t = 0.0;
  bool found = false;
  for (uint i = 0u; i < steps; ++i) {
    const float t = step_distance * float(i + 1u);
    const float3 position = origin + direction * t;
    const float4 clip = mul(ubo.view_proj, float4(position, 1.0));
    if (clip.w <= 0.0001) {
      break;
    }
    const float2 uv = clip.xy / clip.w * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
      break;
    }
    const float ray_depth = clip.z / clip.w;
    const float scene_depth = sample_depth(uv);
    if (scene_depth >= 0.99999) {
      previous_t = t;
      continue;
    }
    float hiz_depth = 0.0;
    if (t > max_distance * 0.8) {
      hiz_depth = hiz3.Sample(hierro_sampler(push.hiz3_samp), uv).r;
    } else if (t > max_distance * 0.55) {
      hiz_depth = hiz2.Sample(hierro_sampler(push.hiz2_samp), uv).r;
    } else if (t > max_distance * 0.28) {
      hiz_depth = hiz1.Sample(hierro_sampler(push.hiz1_samp), uv).r;
    } else {
      hiz_depth = hiz0.Sample(hierro_sampler(push.hiz0_samp), uv).r;
    }
    if (ray_depth < hiz_depth - 0.0005) {
      previous_t = t;
      continue;
    }
    if (ray_depth > scene_depth && ray_depth - scene_depth < max(thickness * 0.25, 0.005)) {
      found = true;
      hit_t = t;
      break;
    }
    previous_t = t;
  }
  if (!found) {
    return result;
  }

  float low = previous_t;
  float high = hit_t;
  for (int refine = 0; refine < 4; ++refine) {
    const float middle = (low + high) * 0.5;
    const float3 position = origin + direction * middle;
    const float4 clip = mul(ubo.view_proj, float4(position, 1.0));
    if (clip.w <= 0.0001) {
      break;
    }
    const float2 uv = clip.xy / clip.w * 0.5 + 0.5;
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
      break;
    }
    const float ray_depth = clip.z / clip.w;
    const float scene_depth = sample_depth(uv);
    if (ray_depth > scene_depth) {
      high = middle;
    } else {
      low = middle;
    }
  }
  const float3 position = origin + direction * high;
  const float4 clip = mul(ubo.view_proj, float4(position, 1.0));
  if (clip.w <= 0.0001) {
    return result;
  }
  const float2 uv = clip.xy / clip.w * 0.5 + 0.5;
  if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
    return result;
  }
  result.color = color_texture.Sample(hierro_sampler(push.color_samp), uv).rgb;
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
  float3 normal = depth_normal(input.uv);
  float roughness = 0.6;
  if (push.normal_tex != 0xffffffffu && ubo.params1.x > 0.5) {
    const float4 normal_roughness =
      hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
    normal = normalize(normal_roughness.xyz);
    roughness = clamp(normal_roughness.a, 0.04, 1.0);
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
    const Hit hit = trace_ray(world_pos + normal * 0.02, ray_dir);
    if (hit.hit) {
      const float2 edge = smoothstep(float2(0.0, 0.0), float2(0.08, 0.08), input.uv)
        * smoothstep(float2(0.0, 0.0), float2(0.08, 0.08), 1.0 - input.uv);
      output.ssr = float4(hit.color, edge.x * edge.y);
    }
  }
  if (ubo.params1.z > 0.5) {
    const Hit hit = trace_ray(world_pos + normal * 0.02, hemisphere);
    if (hit.hit) {
      output.ssgi = float4(hit.color, 1.0);
    }
  }
  return output;
}
