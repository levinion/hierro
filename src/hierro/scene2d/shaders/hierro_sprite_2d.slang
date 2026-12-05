#include "bindless.slang"

struct SpriteInstanceGpu {
  float4 pos_size;
  float4 uv_rect;
  float4 color;
  float4 params; // rotation, anchor.x, anchor.y, flags
  uint tex_index;
  uint samp_index;
  uint pad0;
  uint pad1;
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
  float4 color : TEXCOORD2;
  nointerpolation uint flags : TEXCOORD3;
  nointerpolation uint tex_index : TEXCOORD4;
  nointerpolation uint samp_index : TEXCOORD5;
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
  output.color = instance.color;
  output.flags = uint(instance.params.w);
  output.tex_index = instance.tex_index;
  output.samp_index = instance.samp_index;
  return output;
}

  [shader("fragment")] float4 fragMain(VSOut input) :
  SV_Target {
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
