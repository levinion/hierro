#include "bindless.slang"

struct UiVertex {
  float2 pos;
  float2 uv;
  uint color;
};

struct UiPush {
  UiVertex* verts;
  uint* indices;
  float2 screen_size;
  uint texture;
  uint sampler;
  uint flags;
  int vertex_offset;
  float4 rect_bounds;
  float4 corner_radii;
  float4 border_color;
  float border_width;
  float shadow_softness;
  float pad0;
  float pad1;
};

[[vk::push_constant]]
UiPush push;

struct VSOut {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float4 color : COLOR0;
};

static const uint kPremultipliedAlpha = 1u << 1;
static const uint kSdfRoundedRect = 1u << 2;
static const uint kSdfShadow = 1u << 3;
static const uint kTextAlphaMask = 1u << 4;

float4 unpack_color(uint packed) {
  float4 color = float4(
                   float(packed & 0xffu),
                   float((packed >> 8) & 0xffu),
                   float((packed >> 16) & 0xffu),
                   float((packed >> 24) & 0xffu)
                 )
    / 255.0;
  color.rgb = pow(color.rgb, float3(2.2, 2.2, 2.2));
  return color;
}

float srgb_to_linear(float channel) {
  return channel <= 0.04045 ? channel / 12.92 : pow((channel + 0.055) / 1.055, 2.4);
}

float sd_rounded_box(float2 p, float2 half_size, float4 radii) {
  const float r = clamp(
    (p.x >= 0.0) ? ((p.y >= 0.0) ? radii.z : radii.y) : ((p.y >= 0.0) ? radii.w : radii.x),
    0.0,
    min(half_size.x, half_size.y)
  );
  const float2 q = abs(p) - half_size + float2(r, r);
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

[shader("vertex")] VSOut vertMain(uint vid : SV_VertexID) {
  const int vertex_index = int(push.indices[vid]) + push.vertex_offset;
  const UiVertex vertex = push.verts[vertex_index];
  VSOut output;
  output.pos = float4(
    (vertex.pos.x / push.screen_size.x) * 2.0 - 1.0,
    (vertex.pos.y / push.screen_size.y) * 2.0 - 1.0,
    0.0,
    1.0
  );
  output.uv = vertex.uv;
  output.color = unpack_color(vertex.color);
  return output;
}

  [shader("fragment")] float4 fragMain(VSOut input) :
  SV_Target {
  const bool has_texture = push.texture != 0xffffffffu;
  const uint flags = push.flags;
  float4 color = input.color;

  if ((flags & kTextAlphaMask) != 0u) {
    if (has_texture) {
      color.a *= hierro_texture(push.texture).Sample(hierro_sampler(push.sampler), input.uv).a;
    }
    if ((flags & kPremultipliedAlpha) != 0u) {
      color.rgb *= color.a;
    }
    return color;
  }

  const float2 half_size = max(push.rect_bounds.zw * 0.5, float2(0.0));
  const float2 p = input.pos.xy - (push.rect_bounds.xy + half_size);
  const float4 radii = max(push.corner_radii, float4(0.0));

  if ((flags & kSdfShadow) != 0u) {
    const float distance = sd_rounded_box(p, half_size, radii);
    const float softness = max(push.shadow_softness, 0.5);
    color.a *= 1.0 - smoothstep(-softness, softness, distance);
    if ((flags & kPremultipliedAlpha) != 0u) {
      color.rgb *= color.a;
    }
    return color;
  }

  if (has_texture) {
    color *= hierro_texture(push.texture).Sample(hierro_sampler(push.sampler), input.uv);
  }

  if ((flags & kSdfRoundedRect) != 0u) {
    const float distance = sd_rounded_box(p, half_size, radii);
    const float aa = max(fwidth(distance), 0.5);
    const float outer = 1.0 - smoothstep(-aa, aa, distance);
    color.a *= outer;
    if (push.border_width > 0.0) {
      const float border = min(push.border_width, min(half_size.x, half_size.y));
      const float inner_distance =
        sd_rounded_box(p, max(half_size - border, float2(0.0)), max(radii - border, float4(0.0)));
      const float inner = 1.0 - smoothstep(-aa, aa, inner_distance);
      const float border_mask = clamp(outer - inner, 0.0, 1.0);
      const float4 border_color = float4(
        srgb_to_linear(push.border_color.r),
        srgb_to_linear(push.border_color.g),
        srgb_to_linear(push.border_color.b),
        push.border_color.a
      );
      color.rgb = lerp(color.rgb, border_color.rgb, border_mask / max(outer, 0.0001));
      color.a = max(color.a, outer * border_color.a);
    }
  }

  if ((flags & kPremultipliedAlpha) != 0u) {
    color.rgb *= color.a;
  }
  return color;
}
