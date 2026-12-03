#pragma once

#include "hierro/scene/extract.hpp"
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>

namespace hierro {
namespace detail {

  struct alignas(16) CascadeData {
    std::array<glm::mat4, FrameSceneData::kMaxShadowCascades> view_proj {};
    std::array<float, FrameSceneData::kMaxShadowCascades> splits {};
    std::array<float, FrameSceneData::kMaxShadowCascades> texel_scale {};
    std::array<uint32_t, FrameSceneData::kMaxShadowCascades> shadow_tex { UINT32_MAX,
                                                                          UINT32_MAX,
                                                                          UINT32_MAX,
                                                                          UINT32_MAX };
    std::array<uint32_t, FrameSceneData::kMaxShadowCascades> shadow_samp { UINT32_MAX,
                                                                           UINT32_MAX,
                                                                           UINT32_MAX,
                                                                           UINT32_MAX };
    uint32_t count = 0;
    float blend = 0.1f;
    uint32_t debug = 0;
    float inv_resolution = 1.f / 2048.f;
  };

  static_assert(sizeof(CascadeData) == 336);

  struct alignas(16) SceneMeshUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 camera_pos { 0.f };
    float metallic = 0.f;
    float roughness = 0.5f;
    float shadow_bias = 0.0005f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t has_albedo = 0;
    uint32_t has_metallic_roughness = 0;
    uint32_t use_shadow = 0;
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t shadow_tex = UINT32_MAX;
    uint32_t shadow_samp = UINT32_MAX;
    float shadow_pad0 = 0.f;
    float shadow_pad1 = 0.f;
    float shadow_pad2 = 0.f;
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    float ibl_intensity = 0.85f;
    float normal_scale = 1.f;
    uint32_t has_normal = 0;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t point_light_count = 0;
    uint32_t apply_tonemap = 0;
    uint32_t point_light_pad1 = 0;
    alignas(16) std::array<PointLightData, FrameSceneData::kMaxPointLights> point_lights {};
    alignas(16) CascadeData cascades {};
  };

  static_assert(sizeof(SceneMeshUbo) == 1104);
  static_assert(offsetof(SceneMeshUbo, sky_zenith) == 400);
  static_assert(offsetof(SceneMeshUbo, point_lights) == 512);

  struct alignas(16) SceneSkyUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::vec4 camera_pos { 0.f };
    alignas(16) glm::vec4 sky_zenith { 0.f };
    alignas(16) glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
  };

  static_assert(sizeof(SceneSkyUbo) == 160);

  struct alignas(16) DeferredGbufferUbo {
    glm::mat4 model { 1.f };
    glm::mat4 view { 1.f };
    glm::mat4 proj { 1.f };
    glm::mat4 normal_matrix { 1.f };
    glm::vec4 base_color { 1.f };
    glm::vec4 emissive { 0.f };
    glm::vec4 material_params { 0.f }; // x=normal_scale, yzw=has_albedo/mr/normal
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t mr_tex = UINT32_MAX;
    uint32_t mr_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
  };

  static_assert(sizeof(DeferredGbufferUbo) == 336);

  struct alignas(16) DeferredLightingUbo {
    glm::mat4 inv_view_proj { 1.f };
    glm::mat4 view { 1.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
    glm::vec4 light_color { 1.f };
    glm::vec4 clear_color { 0.f, 0.f, 0.f, 1.f };
    glm::vec4 sky_zenith { 0.f };
    glm::vec4 sky_horizon { 0.f };
    glm::vec4 ground_color { 0.f };
    glm::vec4 sun_dir { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 sun_color { 1.f };
    float ibl_intensity = 0.85f;
    float shadow_bias = 0.0005f;
    float shadow_texel = 1.f / 2048.f;
    uint32_t use_shadow = 0;
    uint32_t point_light_count = 0;
    uint32_t apply_tonemap = 0;
    uint32_t pad0 = 0;
    uint32_t pad1 = 0;
    alignas(16) std::array<PointLightData, FrameSceneData::kMaxPointLights> point_lights {};
    alignas(16) CascadeData cascades {};
  };

  static_assert(sizeof(DeferredLightingUbo) == 896);

  struct DeferredLightingPush {
    uint32_t albedo_tex = UINT32_MAX;
    uint32_t albedo_samp = UINT32_MAX;
    uint32_t normal_tex = UINT32_MAX;
    uint32_t normal_samp = UINT32_MAX;
    uint32_t emissive_tex = UINT32_MAX;
    uint32_t emissive_samp = UINT32_MAX;
    uint32_t depth_tex = UINT32_MAX;
    uint32_t depth_samp = UINT32_MAX;
    uint32_t shadow_tex = UINT32_MAX;
    uint32_t shadow_samp = UINT32_MAX;
    GpuAddress ubo = 0;
  };

  struct alignas(16) SceneShadowUbo {
    glm::mat4 model { 1.f };
    glm::mat4 cascade_view_proj { 1.f };
  };

  static_assert(sizeof(SceneShadowUbo) == 128);

  struct SceneMeshPush {
    GpuAddress verts = 0;
    GpuAddress indices = 0;
    GpuAddress ubo = 0;
  };

  struct SceneSkyPush {
    GpuAddress ubo = 0;
  };

  inline glm::vec4 normalized_light_direction(const glm::vec3& direction) {
    const float length_sq = glm::dot(direction, direction);
    const glm::vec3 value =
      length_sq > 0.000001f ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
    return glm::vec4(value, 0.f);
  }

} // namespace detail
} // namespace hierro
