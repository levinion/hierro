#pragma once

#include "hierro/render/rhi/context.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/math_utils.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>

namespace hierro::scene_internal {

struct alignas(16) RtFallbackUbo {
  glm::mat4 inv_view_proj { 1.f };
  glm::mat4 view_proj { 1.f };
  glm::vec4 camera_pos { 0.f };
  glm::vec4 params0 { 50.f, 0.f, 1.f, 0.f };
  glm::vec4 params1 { 1.f, 0.f, 0.f, 0.f };
  glm::vec4 sun_dir { 0.f, -1.f, 0.f, 0.f };
  glm::vec4 sun_color { 1.f };
  glm::vec4 background_color { 0.08f, 0.10f, 0.14f, 1.f };
  glm::vec4 screen { 1.f / 800.f, 1.f / 600.f, 0.1f, 100.f };
  glm::vec4 params2 { 32.f, 0.f, 0.f, 0.f }; // max trace steps, reserved
  uint32_t env_cubemap_tex = UINT32_MAX;
  uint32_t env_cubemap_sampler = UINT32_MAX;
  float env_max_mip = 0.f;
  float env_intensity = 1.f;
  glm::vec4 env_rotation { 1.f, 0.f, 0.f, 0.f };
};

static_assert(sizeof(RtFallbackUbo) == 288);

struct RtFallbackPush {
  GpuAddress instances = 0;
  GpuAddress tlas_nodes = 0;
  GpuAddress tlas_instance_indices = 0;
  uint32_t tlas_descriptor = UINT32_MAX;
  uint32_t instance_count = 0;
  uint32_t raw_tex = UINT32_MAX;
  uint32_t raw_samp = UINT32_MAX;
  uint32_t depth_tex = UINT32_MAX;
  uint32_t depth_samp = UINT32_MAX;
  uint32_t normal_tex = UINT32_MAX;
  uint32_t normal_samp = UINT32_MAX;
  uint32_t output_image = UINT32_MAX;
  uint32_t pad0 = 0;
  GpuAddress ubo = 0;
};

static_assert(sizeof(RtFallbackPush) == 72);

inline RtFallbackUbo make_rt_fallback_ubo(
  RenderContext& ctx,
  const FrameCamera& camera,
  const FrameLights& lights,
  const Environment& environment,
  const FrameEnvironmentMap& environment_map,
  uint32_t frame,
  const glm::vec4& params0,
  const glm::vec4& params1,
  uint32_t max_steps = 32
) {
  RtFallbackUbo ubo;
  ubo.inv_view_proj = glm::inverse(camera.proj * camera.view);
  ubo.view_proj = camera.proj * camera.view;
  ubo.camera_pos = glm::vec4(camera.camera_pos, 1.f);
  ubo.params0 = params0;
  ubo.params1 = params1;
  const auto normalized = normalized_light_direction(lights.directional_dir);
  ubo.sun_dir = glm::vec4(-normalized.x, -normalized.y, -normalized.z, 0.f);
  ubo.sun_color = glm::vec4(lights.directional_color * lights.directional_intensity, 1.f);
  ubo.background_color = glm::vec4(environment.background_color, 1.f);
  if (environment_map.valid) {
    ubo.env_cubemap_tex = environment_map.cubemap.texture;
    ubo.env_cubemap_sampler = environment_map.cubemap.sampler;
    ubo.env_max_mip = environment_map.max_mip;
    ubo.env_intensity = environment_map.intensity;
    ubo.env_rotation = environment_map.rotation;
  }
  const auto extent = ctx.extent();
  ubo.screen = glm::vec4(
    1.f / float(std::max(extent.width, 1u)),
    1.f / float(std::max(extent.height, 1u)),
    camera.near_plane,
    camera.far_plane
  );
  ubo.params2 = glm::vec4(float(std::max(max_steps, 1u)), 0.f, 0.f, 0.f);
  return ubo;
}

inline Status dispatch_rt_fallback(
  RenderContext& ctx,
  const RtFallbackUbo& ubo,
  const SceneRayTracingData& data,
  ImageId raw,
  ImageId hiz,
  std::optional<ImageId> normal,
  ImageId output
) {
  HIERRO_ASSIGN_OR_RETURN(auto raw_image, ctx.sampled(raw));
  HIERRO_ASSIGN_OR_RETURN(auto hiz_image, ctx.sampled(hiz));
  SampledImage normal_image {};
  if (normal) {
    HIERRO_ASSIGN_OR_RETURN(normal_image, ctx.sampled(*normal));
  }
  HIERRO_ASSIGN_OR_RETURN(auto output_image, ctx.storage(output));
  HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
  const auto extent = ctx.extent();
  ctx.push_data(
    RtFallbackPush {
      data.instances_buffer,
      data.tlas_nodes,
      data.tlas_instance_indices,
      data.tlas_descriptor,
      data.instance_count,
      raw_image.image,
      raw_image.sampler,
      hiz_image.image,
      hiz_image.sampler,
      normal_image.image,
      normal_image.sampler,
      output_image,
      0,
      ubo_address,
    }
  );
  return ctx.dispatch_2d(extent.width, extent.height, 8, 8);
}

} // namespace hierro::scene_internal
