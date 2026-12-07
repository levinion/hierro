#include "bindless.slang"

struct Effects3dFrameUbo {
  float4x4 view_proj;
  float4 camera_right;
  float4 camera_up;
  float4 camera_pos;
  float4 viewport;
};

struct Particle3dInstance {
  float4 position_size;
  float4 color;
  float4 velocity_stretch;
  float4 params; // x = shape (0 soft circle, 1 spark, 2 ring), y = life fade
};

struct Push {
  Particle3dInstance* particles;
  Effects3dFrameUbo* frame;
};

[[vk::push_constant]]
Push push;

struct VSOut {
  float4 pos : SV_Position;
  float2 local : TEXCOORD0;
  float4 color : TEXCOORD1;
  nointerpolation float shape : TEXCOORD2;
};

[shader("vertex")] VSOut vertMain(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
  const Particle3dInstance particle = push.particles[instance_id];
  float2 corner = float2(0.0, 0.0);
  if (vertex_id == 0u || vertex_id == 3u) {
    corner = float2(-1.0, -1.0);
  } else if (vertex_id == 1u) {
    corner = float2(1.0, -1.0);
  } else if (vertex_id == 2u || vertex_id == 4u) {
    corner = float2(1.0, 1.0);
  } else {
    corner = float2(-1.0, 1.0);
  }

  const float3 center = particle.position_size.xyz;
  const float size = max(particle.position_size.w, 0.0001);
  const float3 velocity = particle.velocity_stretch.xyz;
  const float speed = length(velocity);
  const float stretch = max(particle.velocity_stretch.w, 0.0);
  const float3 view_dir = normalize(push.frame->camera_pos.xyz - center);

  float3 offset = float3(0.0, 0.0, 0.0);
  if (particle.params.x > 0.5 && particle.params.x < 1.5) {
    float3 tangent = speed > 1e-5 ? velocity / speed : push.frame->camera_up.xyz;
    float3 side = cross(tangent, view_dir);
    if (length(side) < 1e-4) {
      side = cross(tangent, push.frame->camera_right.xyz);
    }
    if (length(side) < 1e-4) {
      side = push.frame->camera_right.xyz;
    }
    side = normalize(side);
    const float half_length = size * 0.5 + stretch * speed;
    offset = tangent * corner.x * half_length + side * corner.y * size * 0.35;
  } else {
    const float ring_expand = particle.params.x > 1.5 ? 1.0 + particle.params.z * 0.85 : 1.0;
    const float billboard_size = size * 0.5 * ring_expand;
    offset = push.frame->camera_right.xyz * corner.x * billboard_size
      + push.frame->camera_up.xyz * corner.y * billboard_size;
  }

  VSOut output;
  output.pos = mul(push.frame->view_proj, float4(center + offset, 1.0));
  output.local = corner;
  output.color = particle.color;
  output.shape = particle.params.x;
  return output;
}

[shader("fragment")] float4 fragMain(VSOut input) : SV_Target {
  const float2 p = input.local;
  const float distance = length(p);
  float alpha = 1.0;
  float3 rgb = input.color.rgb;

  if (input.shape < 0.5) {
    // Soft core light point.
    const float core = exp(-distance * distance * 4.0);
    alpha = smoothstep(1.0, 0.0, distance);
    rgb *= 0.35 + 0.9 * core;
  } else if (input.shape < 1.5) {
    // Velocity-stretched spark.
    const float edge = 1.0 - smoothstep(0.72, 1.0, abs(p.y));
    const float taper = 1.0 - smoothstep(0.55, 1.0, abs(p.x)) * 0.65;
    alpha = edge * taper;
    const float core = 1.0 - smoothstep(0.0, 0.45, abs(p.y));
    rgb *= 0.6 + 0.8 * core;
  } else {
    // Expanding shock ring.
    const float ring = 1.0 - smoothstep(0.0, 0.16, abs(distance - 0.82));
    alpha = ring;
    rgb *= 1.0 + ring * 0.8;
  }

  const float final_alpha = input.color.a * saturate(alpha);
  if (final_alpha < 0.002) {
    discard;
  }
  return float4(rgb, final_alpha);
}
