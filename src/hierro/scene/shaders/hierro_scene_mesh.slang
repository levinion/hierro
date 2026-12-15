#include "bindless.slang"
#include "hierro_scene_pbr.slang"
#include "hierro_scene_screen.slang"
#include "hierro_scene_skinning.slang"

struct Vertex {
  float pos[3];
  float color[3];
  float uv[2];
  float normal[3];
  float tangent[4];
};

struct SceneFrameUbo {
  float4x4 view;
  float4x4 proj;
  float4 camera_pos;
  float4 light_dir;
  float4 light_color;
  float4 ambient_color; // rgb = ambient color, a = ambient intensity
  float4 sh_irradiance[9];
  uint env_cubemap_tex;
  uint env_cubemap_sampler;
  float env_max_mip;
  float env_intensity;
  float4 env_rotation; // x = cos(rot), y = sin(rot)
  float shadow_bias;
  uint local_light_count;
  uint apply_tonemap;
  uint diffuse_model;
  LocalLightData local_lights[32];
  CascadeData cascades;
};

struct GpuSceneDraw {
  Vertex* verts;
  uint* indices;
  float4x4 model;
  float4x4 normal_matrix;
  float4 base_color;
  float4 emissive;
  float4 color_tint;
  float4 emissive_add;
  float metallic;
  float roughness;
  float normal_scale;
  float alpha_cutoff;
  uint albedo_tex;
  uint albedo_samp;
  uint mr_tex;
  uint mr_samp;
  uint normal_tex;
  uint normal_samp;
  uint skinning_valid;
  uint pad0;
  SkinVertex* skin_weights_address;
  float4x4* joint_matrices_address;
};

struct Push {
  GpuSceneDraw* draws;
  SceneFrameUbo* frame_ubo;
  LocalLightData* cluster_lights;
  ClusterGrid* cluster_grid;
  uint* cluster_light_indices;
  uint cluster_light_count;
  float cluster_z_scale;
  float cluster_z_bias;
  uint cluster_valid;
};

[[vk::push_constant]]
Push push;

struct VSOutput {
  float4 pos : SV_Position;
  float2 uv : TEXCOORD0;
  float3 world_pos : TEXCOORD1;
  float3 normal : TEXCOORD2;
  float4 world_tangent : TEXCOORD3;
  float2 screen_uv : TEXCOORD4;
  nointerpolation uint draw_id : TEXCOORD5;
};

[shader("vertex")] VSOutput
vertMain(uint vid : SV_VertexID, uint base_instance : SV_StartInstanceLocation) {
  const GpuSceneDraw draw = push.draws[base_instance];
  const uint vertex_index = draw.indices[vid];
  const Vertex v = draw.verts[vertex_index];
  const SceneFrameUbo frame = *push.frame_ubo;
  const float4x4 skin = compute_skin_matrix(
    draw.skin_weights_address,
    draw.joint_matrices_address,
    draw.skinning_valid,
    vertex_index
  );
  const float4 local_pos = mul(skin, float4(v.pos[0], v.pos[1], v.pos[2], 1.0));
  const float3 local_normal = mul((float3x3)skin, float3(v.normal[0], v.normal[1], v.normal[2]));
  const float3 local_tangent =
    mul((float3x3)skin, float3(v.tangent[0], v.tangent[1], v.tangent[2]));
  const float4 world = mul(draw.model, float4(local_pos.xyz, 1.0));
  VSOutput o;
  o.pos = mul(frame.proj, mul(frame.view, world));
  o.screen_uv = o.pos.xy / max(o.pos.w, 1e-5) * 0.5 + 0.5;
  o.uv = float2(v.uv[0], v.uv[1]);
  o.world_pos = world.xyz;
  o.normal = normalize(mul((float3x3)draw.normal_matrix, local_normal));
  float3 world_tangent = mul((float3x3)draw.normal_matrix, local_tangent);
  const float tangent_length = length(world_tangent);
  world_tangent = tangent_length > 1e-5 ? world_tangent / tangent_length : float3(1.0, 0.0, 0.0);
  o.world_tangent = float4(world_tangent, v.tangent[3]);
  o.draw_id = base_instance;
  return o;
}

float3 tangent_fallback(float3 normal) {
  const float3 axis = abs(normal.x) < 0.9 ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0);
  return normalize(cross(normal, axis));
}

float3 apply_normal_map(GpuSceneDraw draw, VSOutput input, float3 normal) {
  if (draw.normal_tex == 0xffffffffu) {
    return normal;
  }
  Texture2D<float4> normal_texture = hierro_texture(draw.normal_tex);
  SamplerState normal_sampler = hierro_sampler(draw.normal_samp);
  float3 tangent_normal = normal_texture.Sample(normal_sampler, input.uv).xyz * 2.0 - 1.0;
  if (dot(tangent_normal, tangent_normal) < 1e-6) {
    return normal;
  }
  tangent_normal.xy *= draw.normal_scale;

  float3 tangent = input.world_tangent.xyz - normal * dot(input.world_tangent.xyz, normal);
  if (length(tangent) < 1e-4) {
    tangent = tangent_fallback(normal);
  } else {
    tangent = normalize(tangent);
  }
  const float handedness = input.world_tangent.w < 0.0 ? -1.0 : 1.0;
  const float3 bitangent = cross(normal, tangent) * handedness;
  return normalize(
    tangent * tangent_normal.x + bitangent * tangent_normal.y + normal * tangent_normal.z
  );
}

float4 sample_albedo(GpuSceneDraw draw, VSOutput input) {
  float4 albedo = draw.base_color;
  if (draw.albedo_tex != 0xffffffffu) {
    Texture2D<float4> texture = hierro_texture(draw.albedo_tex);
    SamplerState sampler = hierro_sampler(draw.albedo_samp);
    albedo *= texture.Sample(sampler, input.uv);
  }
  albedo *= draw.color_tint;
  albedo.rgb = lerp(albedo.rgb, float3(1.0, 1.0, 1.0), saturate(draw.emissive_add.a));
  return albedo;
}

float4
shade_fragment(SceneFrameUbo frame, GpuSceneDraw draw, VSOutput input, float4 albedo) {
  float metallic = draw.metallic;
  float roughness = draw.roughness;
  if (draw.mr_tex != 0xffffffffu) {
    Texture2D<float4> texture = hierro_texture(draw.mr_tex);
    SamplerState sampler = hierro_sampler(draw.mr_samp);
    const float4 mr = texture.Sample(sampler, input.uv);
    roughness = mr.g;
    metallic = mr.b;
  }
  roughness = clamp(roughness, 0.04, 1.0);

  const float3 view_dir = normalize(frame.camera_pos.xyz - input.world_pos);
  const float3 base_normal = normalize(input.normal);
  const float3 normal = apply_normal_map(draw, input, base_normal);
  const float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo.rgb, metallic);

  const float3 directional_light_dir = normalize(-frame.light_dir.xyz);
  const float visibility = cascaded_shadow_factor(
    frame.cascades,
    frame.view,
    input.world_pos,
    normal,
    directional_light_dir,
    frame.shadow_bias
  );
  float3 direct = eval_pbr_light(
    albedo.rgb,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    directional_light_dir,
    frame.light_color.rgb * visibility,
    frame.diffuse_model
  );

  const float view_z = -mul(frame.view, float4(input.world_pos, 1.0)).z;
  direct += eval_local_lights(
    &push.frame_ubo->local_lights[0],
    frame.local_light_count,
    push.cluster_lights,
    push.cluster_grid,
    push.cluster_light_indices,
    push.cluster_light_count,
    push.cluster_z_scale,
    push.cluster_z_bias,
    push.cluster_valid,
    input.screen_uv,
    view_z,
    albedo.rgb,
    metallic,
    roughness,
    f0,
    normal,
    view_dir,
    input.world_pos,
    frame.diffuse_model
  );

  float3 indirect;
  if (frame.env_cubemap_tex != 0xffffffffu) {
    indirect = ibl_lighting(
      albedo.rgb,
      metallic,
      roughness,
      f0,
      normal,
      view_dir,
      frame.sh_irradiance,
      frame.env_cubemap_tex,
      frame.env_cubemap_sampler,
      frame.env_max_mip,
      frame.env_intensity,
      frame.env_rotation
    );
  } else {
    indirect = ambient_lighting(
      albedo.rgb,
      metallic,
      frame.ambient_color.rgb,
      frame.ambient_color.a
    );
  }
  float3 hdr = indirect + direct + draw.emissive.rgb + draw.emissive_add.rgb;
  if (frame.cascades.debug != 0u && frame.cascades.count > 0u) {
    hdr = lerp(hdr, cascade_debug_color(frame.cascades, frame.view, input.world_pos) * 0.6, 0.15);
  }
  const float3 color = frame.apply_tonemap != 0u ? aces_filmic(hdr) : hdr;
  return float4(color, albedo.a);
}

[shader("fragment")] float4 fragMain(VSOutput input) : SV_Target {
  const GpuSceneDraw draw = push.draws[input.draw_id];
  const float4 albedo = sample_albedo(draw, input);
  return shade_fragment(*push.frame_ubo, draw, input, albedo);
}

[shader("fragment")] float4 fragMaskMain(VSOutput input) : SV_Target {
  const GpuSceneDraw draw = push.draws[input.draw_id];
  const float4 albedo = sample_albedo(draw, input);
  if (albedo.a < draw.alpha_cutoff) {
    discard;
  }
  return shade_fragment(*push.frame_ubo, draw, input, albedo);
}
