// Immediate-mode 2D canvas shader: pixel-space quads, rounded-box SDF,
// hollow borders, transformed/affine sampled textures, tint, and solid fills.
// Compiled manually into committed SPIR-V binaries so minimal builds do not
// require slangc:
//   slangc hierro_canvas_2d.slang -target spirv -profile spirv_1_6 -g \
//     -warnings-disable 41012 -I . -emit-spirv-directly \
//     -fvk-use-entrypoint-name -entry vertMain -entry fragMain \
//     -capability spvDescriptorHeapEXT -capability SPV_KHR_untyped_pointers \
//     -capability SPV_KHR_physical_storage_buffer -o hierro_canvas_2d.spv
//   slangc hierro_canvas_2d.slang -target spirv -profile spirv_1_5 -g \
//     -warnings-disable 41012 -I . -DHIERRO_BINDLESS_SET=1 \
//     -emit-spirv-directly -fvk-use-entrypoint-name \
//     -entry vertMain -entry fragMain \
//     -capability SPV_KHR_physical_storage_buffer -o hierro_canvas_2d.bindless.spv
#include "bindless.slang"

struct Canvas2dInstance {
  float4 dst;          // x, y, width, height (pixels)
  float4 color;        // solid RGBA or texture tint RGBA
  float4 transform;    // pivot x/y (pixels), cos, sin
  float4 corner_radii; // tl, tr, br, bl (pixels)
  float2 uv0;
  float2 uvx;
  float2 uvy;
  float2 tex_size;
  float border_width;  // > 0 makes the rounded box a hollow ring
  uint tex_index;
  uint samp_index;
  uint flags;          // bit0 solid, bit1 opaque alpha, bit2 nearest
};

struct Push {
  Canvas2dInstance* instances;
  uint width;
  uint height;
  uint first;
};

[[vk::push_constant]]
Push push;

static const uint kFlagSolid = 1u << 0;
static const uint kFlagOpaqueAlpha = 1u << 1;
static const uint kFlagNearest = 1u << 2;
static const uint kFlagShadow = 1u << 3;
static const uint kFlagStraightSource = 1u << 4;
static const uint kFlagAlphaMask = 1u << 5;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : TEXCOORD1;
  float2 local_pos : TEXCOORD2;
  float2 half_size : TEXCOORD3;
  nointerpolation float2 tex_size : TEXCOORD4;
  nointerpolation float4 corner_radii : TEXCOORD5;
  nointerpolation float border_width : TEXCOORD6;
  nointerpolation uint tex_index : TEXCOORD7;
  nointerpolation uint samp_index : TEXCOORD8;
  nointerpolation uint flags : TEXCOORD9;
};

[shader("vertex")]
VSOut vertMain(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
  const Canvas2dInstance inst = push.instances[push.first + iid];
  const uint corner = vid % 6u;
  float2 local = float2(0.0, 0.0);
  if (corner == 0u || corner == 3u) {
    local = float2(0.0, 0.0);
  } else if (corner == 1u) {
    local = float2(1.0, 0.0);
  } else if (corner == 2u || corner == 4u) {
    local = float2(1.0, 1.0);
  } else {
    local = float2(0.0, 1.0);
  }
  float2 pixel = inst.dst.xy + local * inst.dst.zw;
  const float2 relative = pixel - inst.transform.xy;
  const float c = inst.transform.z;
  const float s = inst.transform.w;
  pixel = inst.transform.xy
    + float2(relative.x * c - relative.y * s, relative.x * s + relative.y * c);
  VSOut output;
  output.pos = float4(
    pixel.x / float(push.width) * 2.0 - 1.0,
    pixel.y / float(push.height) * 2.0 - 1.0,
    0.0,
    1.0
  );
  output.uv = inst.uv0 + local.x * inst.uvx + local.y * inst.uvy;
  output.color = inst.color;
  // Pixel-space offset from the quad center, computed from the unrotated
  // local position so rounded corners rotate with the quad.
  output.local_pos = (local - 0.5) * inst.dst.zw;
  output.half_size = 0.5 * inst.dst.zw;
  output.tex_size = inst.tex_size;
  output.corner_radii = inst.corner_radii;
  output.border_width = inst.border_width;
  output.tex_index = inst.tex_index;
  output.samp_index = inst.samp_index;
  output.flags = inst.flags;
  return output;
}

// Inigo Quilez 4-corner rounded-box SDF (corner_radii = tl, tr, br, bl).
float rounded_box_distance(float2 p, float2 half_size, float4 radii) {
  const float corner = (p.x > 0.0)
    ? ((p.y > 0.0) ? radii.z : radii.y)
    : ((p.y > 0.0) ? radii.w : radii.x);
  const float r = clamp(corner, 0.0, min(half_size.x, half_size.y));
  const float2 q = abs(p) - half_size + float2(r, r);
  return length(max(q, float2(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
}

[shader("fragment")]
float4 fragMain(VSOut input) : SV_Target {
  const uint flags = input.flags;
  float4 result;
  if ((flags & kFlagSolid) != 0u) {
    result = float4(input.color.rgb * input.color.a, input.color.a);
  } else {
    float2 uv = input.uv;
    if ((flags & kFlagNearest) != 0u) {
      uv = (floor(uv * input.tex_size) + 0.5) / input.tex_size;
    }
    float4 texel = hierro_texture(input.tex_index)
                     .Sample(hierro_sampler(input.samp_index), uv);
    if ((flags & kFlagOpaqueAlpha) != 0u) {
      texel.a = 1.0;
    }
    if ((flags & kFlagAlphaMask) != 0u) {
      // Glyph / alpha-mask sampling: vertex color provides the tint.
      const float a = input.color.a * texel.a;
      result = float4(input.color.rgb * a, a);
    } else {
      if ((flags & kFlagStraightSource) != 0u) {
        texel.rgb *= texel.a;
      }
      // Premultiplied tint: rgb scaled by tint.rgb and tint.a, alpha by tint.a.
      result = float4(
        texel.rgb * input.color.rgb * input.color.a,
        texel.a * input.color.a
      );
    }
  }

  if ((flags & kFlagShadow) != 0u) {
    // Soft rounded-box drop shadow; border_width carries the softness.
    const float softness = max(input.border_width, 0.5);
    const float margin = max(input.border_width, 0.0) + 1.0;
    const float2 shadow_half = max(input.half_size - float2(margin, margin), float2(0.0));
    const float dist = rounded_box_distance(input.local_pos, shadow_half, input.corner_radii);
    const float mask = 1.0 - smoothstep(-softness, softness, dist);
    if (mask <= 0.0) {
      discard;
    }
    result *= mask;
    return result;
  }

  const bool shaped = input.border_width > 0.0
    || input.corner_radii.x > 0.0
    || input.corner_radii.y > 0.0
    || input.corner_radii.z > 0.0
    || input.corner_radii.w > 0.0;
  if (shaped) {
    // 1px anti-aliased rounded-box edge. With a border width the quad
    // becomes a hollow ring: the inner edge cuts out everything deeper than
    // border_width inside the outer rounded box.
    const float dist = rounded_box_distance(
      input.local_pos,
      input.half_size,
      input.corner_radii
    );
    float mask = 1.0 - smoothstep(-0.5, 0.5, dist);
    if (input.border_width > 0.0) {
      mask *= smoothstep(-0.5, 0.5, dist + input.border_width);
    }
    if (mask <= 0.0) {
      discard;
    }
    result *= mask;
  }
  return result;
}
