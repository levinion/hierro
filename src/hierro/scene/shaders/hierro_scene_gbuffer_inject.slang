#include "bindless.slang"
#include "hierro_scene_screen.slang"

struct ExternalGbufferUbo {
  float4x4 view;
  float4x4 proj;
  float4x4 inv_view;
  float4 params0; // normal_space, normal_packed, depth_mode, near
  float4 params1; // far, default_metallic, default_roughness, has_emissive
};

struct Push {
  uint albedo_tex;
  uint albedo_samp;
  uint normal_tex;
  uint normal_samp;
  uint emissive_tex;
  uint emissive_samp;
  uint depth_tex;
  uint depth_samp;
  ExternalGbufferUbo* ubo;
};

[[vk::push_constant]]
Push push;

struct GBufferOut {
  float4 albedo_metallic : SV_Target0;
  float4 normal_roughness : SV_Target1;
  float4 emissive_mask : SV_Target2;
};

[shader("vertex")]
FullscreenVSOut vertMain(uint vid : SV_VertexID) {
  return fullscreen_triangle(vid);
}

float3 unpack_normal(float4 sample_value, ExternalGbufferUbo ubo) {
  float3 normal = ubo.params0.y > 0.5 ? sample_value.xyz * 2.0 - 1.0 : sample_value.xyz;
  if (dot(normal, normal) < 1e-8) {
    normal = float3(0.0, 0.0, 1.0);
  }
  normal = normalize(normal);
  if (ubo.params0.x > 0.5) {
    normal = normalize(mul((float3x3)ubo.inv_view, normal));
  }
  return normal;
}

[shader("fragment")]
GBufferOut fragMain(FullscreenVSOut input, out float depth : SV_Depth) : SV_Target {
  ExternalGbufferUbo ubo = *push.ubo;
  const float4 albedo_metallic =
    hierro_texture(push.albedo_tex).Sample(hierro_sampler(push.albedo_samp), input.uv);
  const float4 normal_roughness =
    hierro_texture(push.normal_tex).Sample(hierro_sampler(push.normal_samp), input.uv);
  const float4 depth_sample =
    hierro_texture(push.depth_tex).Sample(hierro_sampler(push.depth_samp), input.uv);

  float ndc_depth = depth_sample.r;
  if (ubo.params0.z > 0.5) {
    const float linear_depth = depth_sample.r;
    const float near_plane = max(ubo.params0.w, 1e-5);
    const float far_plane = max(ubo.params1.x, near_plane + 1e-4);
    if (linear_depth <= 0.0 || linear_depth >= far_plane) {
      discard;
    }
    ndc_depth = far_plane * (linear_depth - near_plane)
      / max(linear_depth * (far_plane - near_plane), 1e-6);
  }
  if (ndc_depth <= 0.0 || ndc_depth >= 0.99999) {
    discard;
  }

  float4 emissive = float4(0.0, 0.0, 0.0, 1.0);
  if (push.emissive_tex != 0xffffffffu && ubo.params1.w > 0.5) {
    emissive = hierro_texture(push.emissive_tex)
                 .Sample(hierro_sampler(push.emissive_samp), input.uv);
    if (emissive.a <= 0.5) {
      discard;
    }
  }

  GBufferOut output;
  output.albedo_metallic = float4(
    albedo_metallic.rgb,
    albedo_metallic.a > 0.0 ? saturate(albedo_metallic.a) : saturate(ubo.params1.y)
  );
  output.normal_roughness = float4(
    unpack_normal(normal_roughness, ubo),
    normal_roughness.a > 0.0 ? saturate(normal_roughness.a)
                             : saturate(ubo.params1.z)
  );
  output.emissive_mask = float4(emissive.rgb, 1.0);
  depth = ndc_depth;
  return output;
}
