#pragma once

#include "hierro/core/assets.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/environment_map.hpp"
#include <entt/entity/entity.hpp>
#include "hierro/core/status.hpp"
#include <cstdint>
#include <array>
#include <string>
#include <glm/glm.hpp>
#include <vector>

namespace hierro {

struct ExtractCoreSet {};

struct ExtractBaseColorSet {};

struct ExtractSsrSet {};

struct ExtractSsgiSet {};

struct ExtractAntiAliasingSet {};

struct ExtractPostProcessSet {};

struct ExtractCullingSet {};

struct DrawItem {
  glm::mat4 model { 1.f };
  glm::mat4 normal_matrix { 1.f };
  glm::vec4 base_color { 1.f };
  float metallic = 0.f;
  float roughness = 0.5f;
  glm::vec3 emissive { 0.f };
  glm::vec4 color_tint { 1.f, 1.f, 1.f, 1.f };
  glm::vec4 emissive_add { 0.f };
  MeshAddress mesh;
  MeshHandle mesh_handle;
  std::vector<glm::mat4> joint_matrices;
  uint32_t entity_id = 0;
  MeshBounds local_bounds;
  glm::vec3 world_sphere_center { 0.f };
  float world_sphere_radius = 0.f;
  SampledImage albedo; // { UINT32_MAX, UINT32_MAX } when untextured.
  SampledImage metallic_roughness; // { UINT32_MAX, UINT32_MAX } when absent.
  SampledImage normal_map; // { UINT32_MAX, UINT32_MAX } when absent.
  float normal_scale = 1.f;
  float alpha_cutoff = 0.f;
  AlphaMode alpha_mode = AlphaMode::Opaque;
  RenderLayers layers = RenderLayers::layer(0);
};

struct alignas(16) LocalLightData {
  glm::vec4 position_range { 0.f };
  glm::vec4 color_intensity { 0.f };
  glm::vec4 direction_inner { 0.f };
  glm::vec4 type_outer_pad { 0.f };
};

static_assert(sizeof(LocalLightData) == 64);

// Algorithm-independent camera data for one extracted frame. Render features
// that need jitter (TAA) may modify proj after extraction.
struct FrameCamera {
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::mat4 proj_unjittered { 1.f };
  glm::mat4 view_proj_unjittered { 1.f };
  glm::mat4 camera_world { 1.f };
  glm::vec3 camera_pos { 0.f };
  float fov_y_deg = 45.f;
  float near_plane = 0.1f;
  float far_plane = 100.f;
  float aspect_ratio = 1.f;
  int32_t order = 0;
  CameraTarget target {};
  bool valid = false;
  RenderLayers layers = RenderLayers::layer(0);
  entt::entity entity = entt::null;
};

// Every active camera for the frame, including the primary swapchain camera
// and offscreen CameraTarget::Image cameras, sorted by Camera::order.
struct FrameViews {
  std::vector<FrameCamera> views;
};

struct FrameLights {
  static constexpr uint32_t kMaxLocalLights = 256;

  glm::vec3 directional_dir { 0.f, -1.f, -1.f };
  glm::vec3 directional_color { 1.f };
  float directional_intensity = 1.f;
  bool cast_shadows = false;
  float shadow_bias = 0.0005f;
  float shadow_max_distance = 50.f;

  std::vector<LocalLightData> local_lights;
};

struct FrameDraws {
  std::vector<DrawItem> items;
  // All visible draws before the primary-camera layer filter. Secondary
  // cameras use this list with their own RenderLayers.
  std::vector<DrawItem> all_items;
  // Monotonic per-extraction revision used to cache the GPU draw table upload.
  uint64_t revision = 0;
};

struct VisibleDraws {
  // Indices into FrameDraws::items. The primary camera consumes visible;
  // offscreen views filter FrameDraws::all_items by their own layers.
  std::vector<uint32_t> visible;
  std::vector<uint32_t> occlusion_candidates;
};

FrameEnvironmentMap
resolve_environment_map(entt::registry& registry, ResourceManager& resources, entt::entity entity);

hierro::Status
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio);

} // namespace hierro
