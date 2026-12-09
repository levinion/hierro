#pragma once

#include "hierro/core/types.hpp"
#include "hierro/render/context.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/lighting_ubo.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/render_data.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace hierro::scene_internal {

// Forward and transparent mesh shaders share this frame layout. The fallback
// local-light list is deliberately capped; clustered rendering uses the GPU
// buffers below instead.
constexpr uint32_t kFallbackLocalLights = 32;

struct alignas(16) SceneFrameUbo {
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::vec4 camera_pos { 0.f };
  glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
  glm::vec4 light_color { 1.f };
  glm::vec4 ambient_color { 1.f, 1.f, 1.f, 0.25f };
  std::array<glm::vec4, 9> sh_irradiance {};
  uint32_t env_cubemap_tex = UINT32_MAX;
  uint32_t env_cubemap_sampler = UINT32_MAX;
  float env_max_mip = 0.f;
  float env_intensity = 1.f;
  glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
  float shadow_bias = 0.0005f;
  uint32_t local_light_count = 0;
  uint32_t apply_tonemap = 0;
  uint32_t diffuse_model = 0;
  alignas(16) std::array<LocalLightData, kFallbackLocalLights> local_lights {};
  alignas(16) CascadeUboData cascades {};
};

static_assert(sizeof(SceneFrameUbo) == 2784);

struct alignas(16) SceneDrawUbo {
  glm::mat4 model { 1.f };
  glm::mat4 normal_matrix { 1.f };
  glm::vec4 base_color { 1.f };
  glm::vec4 emissive { 0.f };
  glm::vec4 color_tint { 1.f };
  glm::vec4 emissive_add { 0.f };
  float metallic = 0.f;
  float roughness = 0.5f;
  float normal_scale = 1.f;
  float alpha_cutoff = 0.f;
  uint32_t albedo_tex = UINT32_MAX;
  uint32_t albedo_samp = UINT32_MAX;
  uint32_t mr_tex = UINT32_MAX;
  uint32_t mr_samp = UINT32_MAX;
  uint32_t normal_tex = UINT32_MAX;
  uint32_t normal_samp = UINT32_MAX;
  uint32_t skinning_valid = 0;
  uint32_t pad1 = 0;
  uint64_t skin_weights_address = 0;
  uint64_t joint_matrices_address = 0;
};

static_assert(sizeof(SceneDrawUbo) == 256);

struct ClusterPush {
  GpuAddress lights = 0;
  GpuAddress cluster_grid = 0;
  GpuAddress light_indices = 0;
  uint32_t light_count = 0;
  float z_scale = 0.f;
  float z_bias = 0.f;
  uint32_t valid = 0;
};

static_assert(sizeof(ClusterPush) == 40);

struct SceneMeshPush {
  GpuAddress verts = 0;
  GpuAddress indices = 0;
  GpuAddress frame_ubo = 0;
  GpuAddress draw_ubo = 0;
  ClusterPush cluster {};
};

static_assert(sizeof(SceneMeshPush) == 72);

inline ClusterPush make_cluster_push(const FrameClusteredLights* clustered) {
  ClusterPush push;
  if (clustered && clustered->valid) {
    push.lights = clustered->lights_buffer;
    push.cluster_grid = clustered->cluster_grid;
    push.light_indices = clustered->light_indices;
    push.light_count = clustered->light_count;
    push.z_scale = clustered->z_scale;
    push.z_bias = clustered->z_bias;
    push.valid = 1;
  }
  return push;
}

inline SceneDrawUbo make_scene_draw_ubo(const DrawItem& draw, GpuAddress joint_matrices_address) {
  SceneDrawUbo ubo;
  ubo.model = draw.model;
  ubo.normal_matrix = draw.normal_matrix;
  ubo.base_color = draw.base_color;
  ubo.emissive = glm::vec4(draw.emissive, 0.f);
  ubo.color_tint = draw.color_tint;
  ubo.emissive_add = draw.emissive_add;
  ubo.metallic = draw.metallic;
  ubo.roughness = draw.roughness;
  ubo.normal_scale = draw.normal_scale;
  ubo.alpha_cutoff = draw.alpha_cutoff;
  ubo.albedo_tex = draw.albedo.image;
  ubo.albedo_samp = draw.albedo.sampler;
  ubo.mr_tex = draw.metallic_roughness.image;
  ubo.mr_samp = draw.metallic_roughness.sampler;
  ubo.normal_tex = draw.normal_map.image;
  ubo.normal_samp = draw.normal_map.sampler;
  ubo.skinning_valid =
    draw.mesh.skin_weights != 0 && joint_matrices_address != 0 && !draw.joint_matrices.empty() ? 1u
                                                                                               : 0u;
  ubo.skin_weights_address = draw.mesh.skin_weights;
  ubo.joint_matrices_address = joint_matrices_address;
  return ubo;
}

inline hierro::StatusOr<GpuAddress>
upload_joint_matrices(RenderContext& ctx, const DrawItem& draw) {
  if (draw.mesh.skin_weights == 0 || draw.joint_matrices.empty()) {
    return GpuAddress(0);
  }
  return ctx.upload_transient(
    draw.joint_matrices.data(),
    draw.joint_matrices.size() * sizeof(glm::mat4),
    16
  );
}

inline void fill_scene_frame_ubo(
  SceneFrameUbo& frame,
  const FrameCamera& camera,
  const FrameLights& lights,
  const Environment& environment,
  const FrameEnvironmentMap& environment_map,
  const FrameShadowCascades* cascades,
  uint32_t active_cascades,
  const std::array<uint32_t, FrameShadowCascades::kMaxCascades>& resolutions,
  const std::array<SampledImage, FrameShadowCascades::kMaxCascades>& shadows,
  bool apply_tonemap
) {
  frame.view = camera.view;
  frame.proj = camera.proj;
  frame.camera_pos = glm::vec4(camera.camera_pos, 1.f);
  frame.light_dir = normalized_light_direction(lights.directional_dir);
  frame.light_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
  frame.ambient_color =
    glm::vec4(environment.ambient_color, environment.ambient_intensity);
  frame.sh_irradiance = environment_map.sh_irradiance;
  frame.env_cubemap_tex =
    environment_map.valid ? environment_map.cubemap.texture : UINT32_MAX;
  frame.env_cubemap_sampler =
    environment_map.valid ? environment_map.cubemap.sampler : UINT32_MAX;
  frame.env_max_mip = environment_map.valid ? environment_map.max_mip : 0.f;
  frame.env_intensity = environment_map.valid ? environment_map.intensity : 1.f;
  frame.env_rotation =
    environment_map.valid ? environment_map.rotation : glm::vec4(1.f, 0.f, 0.f, 0.f);
  frame.shadow_bias = lights.shadow_bias;
  frame.local_light_count =
    static_cast<uint32_t>(std::min<size_t>(lights.local_lights.size(), kFallbackLocalLights));
  for (uint32_t i = 0; i < frame.local_light_count; ++i) {
    frame.local_lights[i] = lights.local_lights[i];
  }
  frame.apply_tonemap = apply_tonemap ? 1u : 0u;
  frame.diffuse_model = static_cast<uint32_t>(environment.diffuse_model);
  fill_cascade_ubo(frame.cascades, cascades, active_cascades, resolutions, shadows);
}

} // namespace hierro::scene_internal
