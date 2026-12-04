#pragma once

#include "hierro/core/assets.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/core/status.hpp"
#include <array>
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace hierro {

struct DrawItem {
  glm::mat4 model { 1.f };
  glm::vec4 base_color { 1.f };
  float metallic = 0.f;
  float roughness = 0.5f;
  glm::vec3 emissive { 0.f };
  MeshAddress mesh;
  uint32_t entity_id = 0;
  MeshBounds local_bounds;
  glm::vec3 world_sphere_center { 0.f };
  float world_sphere_radius = 0.f;
  SampledImage albedo; // { UINT32_MAX, UINT32_MAX } when untextured.
  SampledImage metallic_roughness; // { UINT32_MAX, UINT32_MAX } when absent.
  SampledImage normal_map; // { UINT32_MAX, UINT32_MAX } when absent.
  float normal_scale = 1.f;
};

struct PointLightData {
  glm::vec4 position_range { 0.f };
  glm::vec4 color_intensity { 0.f };
};

struct FrameSceneData {
  static constexpr uint32_t kMaxPointLights = 8;

  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::vec3 camera_pos { 0.f };
  glm::vec3 light_dir { 0.f, -1.f, -1.f };
  glm::vec3 light_color { 1.f };
  float light_intensity = 1.f;
  bool cast_shadows = false;
  float shadow_bias = 0.0005f;
  static constexpr uint32_t kMaxShadowCascades = 4;
  uint32_t shadow_cascade_count = 0;
  std::array<glm::mat4, kMaxShadowCascades> cascade_view_proj {};
  std::array<float, kMaxShadowCascades> cascade_split_depths {};
  std::array<float, kMaxShadowCascades> cascade_world_texel {};
  float shadow_cascade_blend = 0.1f;
  bool debug_shadow_cascades = false;
  bool enable_jitter = false;
  glm::mat4 proj_unjittered { 1.f };
  glm::mat4 view_proj_unjittered { 1.f };
  glm::mat4 prev_view_proj_unjittered { 1.f };
  glm::vec2 jitter_ndc { 0.f };
  uint64_t frame_index = 0;
  bool history_valid = false;
  std::array<PointLightData, kMaxPointLights> point_lights {};
  uint32_t point_light_count = 0;
  Environment environment;
  std::vector<DrawItem> draws;
  // Indices into draws. visible_draws is consumed by camera renderers; the
  // shadow pass always consumes the full draws list.
  std::vector<uint32_t> visible_draws;
  std::vector<uint32_t> occlusion_candidates;
};

struct CullingStats {
  uint32_t total_draws = 0;
  uint32_t frustum_culled = 0;
  uint32_t occlusion_culled = 0;
  uint32_t visible_draws = 0;
};

hierro::StatusOr<FrameSceneData>
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio);
hierro::StatusOr<FrameSceneData>
extract_scene(Scene& scene, ResourceManager& resources, float aspect_ratio);

} // namespace hierro
