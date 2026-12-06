#include "bindless.slang"

struct SpriteInstanceGpu {
  float4 pos_size;
  float4 uv_rect;
  float4 color;
  float4 params; // rotation, anchor.x, anchor.y, flags
  float4 stroke_color;
  float4 shape_params; // corner_radius, stroke_width, param0, param1
  float4 shape_params2; // feather, inner_radius_ratio, 0, 0
  uint tex_index;
  uint samp_index;
  uint shape_kind;
  uint pad0;
};

struct Sprite2dFrameUbo {
  float4x4 view_proj;
  float4 viewport_time;
};

struct Push {
  SpriteInstanceGpu* instances;
  Sprite2dFrameUbo* frame;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float2 local_uv : TEXCOORD1;
  float2 shape_size : TEXCOORD2;
  float4 color : TEXCOORD3;
  nointerpolation float4 stroke_color : TEXCOORD4;
  nointerpolation float4 shape_params : TEXCOORD5;
  nointerpolation float4 shape_params2 : TEXCOORD6;
  nointerpolation uint flags : TEXCOORD7;
  nointerpolation uint shape_kind : TEXCOORD8;
  nointerpolation uint tex_index : TEXCOORD9;
  nointerpolation uint samp_index : TEXCOORD10;
};

[shader("vertex")] VSOut vertMain(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
  const SpriteInstanceGpu instance = push.instances[instance_id];
  float2 local = float2(0.0, 0.0);
  const uint corner = vertex_id % 6u;
  if (corner == 0u || corner == 3u) {
    local = float2(0.0, 0.0);
  } else if (corner == 1u) {
    local = float2(1.0, 0.0);
  } else if (corner == 2u || corner == 4u) {
    local = float2(1.0, 1.0);
  } else {
    local = float2(0.0, 1.0);
  }

  const float2 anchor = instance.params.yz;
  const float2 local_pos = (local - anchor) * instance.pos_size.zw;
  const float rotation = instance.params.x;
  const float c = cos(rotation);
  const float s = sin(rotation);
  const float2 rotated =
    float2(local_pos.x * c - local_pos.y * s, local_pos.x * s + local_pos.y * c);
  const float4 world = float4(instance.pos_size.xy + rotated, 0.0, 1.0);

  VSOut output;
  output.pos = mul(push.frame->view_proj, world);
  output.uv = lerp(instance.uv_rect.xy, instance.uv_rect.zw, local);
  output.local_uv = local;
  output.shape_size = instance.pos_size.zw;
  output.color = instance.color;
  output.stroke_color = instance.stroke_color;
  output.shape_params = instance.shape_params;
  output.shape_params2 = instance.shape_params2;
  output.flags = uint(instance.params.w);
  output.shape_kind = instance.shape_kind;
  output.tex_index = instance.tex_index;
  output.samp_index = instance.samp_index;
  return output;
}

float circle_distance(float2 p, float2 size, float inner_ratio) {
  const float outer = min(size.x, size.y) * 0.5;
  const float inner = outer * saturate(inner_ratio);
  if (inner <= 0.0001) {
    return length(p) - outer;
  }
  const float middle = (outer + inner) * 0.5;
  const float half_thickness = (outer - inner) * 0.5;
  return abs(length(p) - middle) - half_thickness;
}

float rounded_rect_distance(float2 p, float2 size, float radius) {
  const float2 half_size = size * 0.5;
  const float r = min(max(radius, 0.0), min(half_size.x, half_size.y));
  const float2 q = abs(p) - half_size + r;
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

float capsule_distance(float2 p, float2 size) {
  const float radius = max(size.y * 0.5, 0.0001);
  const float half_length = max(size.x * 0.5 - radius, 0.0);
  const float2 q = float2(abs(p.x) - half_length, abs(p.y));
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

float polygon_distance(float2 p, float2 size, float sides) {
  const float n = max(round(sides), 3.0);
  const float sector = 6.28318530718 / n;
  const float angle = atan2(p.y, p.x);
  const float wrapped = angle - sector * floor((angle + sector * 0.5) / sector);
  const float radius = min(size.x, size.y) * 0.5;
  const float apothem = radius * cos(3.14159265359 / n);
  return length(p) * cos(wrapped) - apothem;
}

float arc_distance(float2 p, float2 size, float start_angle, float sweep, float inner_ratio) {
  const float outer = min(size.x, size.y) * 0.5;
  const float inner = outer * saturate(inner_ratio);
  const float middle = (outer + inner) * 0.5;
  const float half_thickness = max((outer - inner) * 0.5, 0.0001);
  const float radius = length(p);
  const float angle = atan2(p.y, p.x);
  const float relative =
    angle - start_angle - 6.28318530718 * floor((angle - start_angle) / 6.28318530718);
  const float radial = abs(radius - middle) - half_thickness;
  if (relative <= sweep) {
    return radial;
  }
  const float edge = min(relative - sweep, 6.28318530718 - relative) * radius;
  return max(radial, edge);
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  if (input.shape_kind == 0u) {
    float4 color = input.color;
    if ((input.flags & 1u) != 0u) {
      const float distance = length(input.local_uv - 0.5);
      color.a *= 1.0 - smoothstep(0.42, 0.5, distance);
    }
    if (input.tex_index != 0xffffffffu) {
      const float4 sampled =
        hierro_texture(input.tex_index).Sample(hierro_sampler(input.samp_index), input.uv);
      color *= sampled;
    }
    return color;
  }

  const float2 p = (input.local_uv - 0.5) * input.shape_size;
  if (input.shape_kind == 6u) {
    const float radius = max(min(input.shape_size.x, input.shape_size.y) * 0.5, 0.0001);
    const float r2 = dot(p, p) / (radius * radius);
    const float falloff = max(input.shape_params.z, 0.0001);
    const float glow = exp(-r2 * falloff);
    return float4(input.color.rgb * glow, input.color.a * glow);
  }

  float d = 0.0;
  if (input.shape_kind == 1u) {
    d = circle_distance(p, input.shape_size, input.shape_params.w);
  } else if (input.shape_kind == 2u) {
    d = rounded_rect_distance(p, input.shape_size, input.shape_params.x);
  } else if (input.shape_kind == 3u) {
    d = capsule_distance(p, input.shape_size);
  } else if (input.shape_kind == 4u) {
    d = polygon_distance(p, input.shape_size, input.shape_params.z);
  } else if (input.shape_kind == 5u) {
    d = arc_distance(
      p,
      input.shape_size,
      input.shape_params.z,
      input.shape_params.w,
      input.shape_params2.y
    );
  }

  const float aa = max(fwidth(d), 0.0001) + max(input.shape_params2.x, 0.0);
  const float fill = 1.0 - smoothstep(-aa, aa, d);
  float4 result = float4(input.color.rgb, input.color.a * fill);
  const float stroke_width = max(input.shape_params.y, 0.0);
  if (input.stroke_color.a > 0.0 && stroke_width > 0.0) {
    const float stroke = 1.0 - smoothstep(stroke_width - aa, stroke_width + aa, abs(d));
    result = lerp(result, input.stroke_color, stroke);
  }
  return result;
}
