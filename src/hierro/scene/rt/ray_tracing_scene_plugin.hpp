#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/types.hpp"
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace hierro {

enum class RayTraceBackend : uint8_t { Auto = 0, Hardware = 1, Software = 2 };

enum class RayTracePreset : uint8_t { Draft = 0, Balanced = 1, Quality = 2 };

struct RayTraceSettings {
  RayTracePreset preset = RayTracePreset::Balanced;
  RayTraceBackend requested_backend = RayTraceBackend::Auto;
  uint32_t max_bounces = 2; // 1..4
  uint32_t samples_per_pixel = 1; // 1..4
  float sun_angular_radius = 0.02f;
  bool enable_accumulation = true;
  bool reset_accumulation = false;
};

inline void apply_preset(RayTraceSettings& settings, RayTracePreset preset) {
  settings.preset = preset;
  settings.requested_backend = RayTraceBackend::Auto;
  switch (preset) {
    case RayTracePreset::Draft:
      settings.samples_per_pixel = 1;
      settings.max_bounces = 1;
      settings.enable_accumulation = false;
      break;
    case RayTracePreset::Balanced:
      settings.samples_per_pixel = 1;
      settings.max_bounces = 2;
      settings.enable_accumulation = true;
      break;
    case RayTracePreset::Quality:
      settings.samples_per_pixel = 2;
      settings.max_bounces = 4;
      settings.enable_accumulation = true;
      break;
  }
}

// Software BVH2 node. Internal nodes keep their two children adjacent; leaves
// store a range in the corresponding triangle/instance index array.
struct alignas(16) BvhNode {
  glm::vec3 aabb_min { 0.f };
  uint32_t left_or_first = 0;
  glm::vec3 aabb_max { 0.f };
  uint32_t tri_count = 0;
};

static_assert(sizeof(BvhNode) == 32);

// Shared GPU instance record for the software and hardware path tracers.
// The hardware path only uses the transformed material data; software uses the
// vertex/index and local-BVH addresses as well.
struct alignas(16) RtInstanceGpuData {
  glm::mat4 model { 1.f };
  glm::mat4 inv_model { 1.f };
  glm::mat4 normal_matrix { 1.f };
  glm::vec4 base_color { 1.f };
  glm::vec4 emissive_alpha { 0.f };
  GpuAddress verts = 0;
  GpuAddress indices = 0;
  GpuAddress blas_nodes = 0;
  GpuAddress blas_tri_indices = 0;
  float metallic = 0.f;
  float roughness = 0.5f;
  float normal_scale = 1.f;
  uint32_t has_albedo = 0;
  uint32_t albedo_tex = UINT32_MAX;
  uint32_t albedo_samp = UINT32_MAX;
  uint32_t has_mr = 0;
  uint32_t mr_tex = UINT32_MAX;
  uint32_t mr_samp = UINT32_MAX;
  uint32_t has_normal = 0;
  uint32_t normal_tex = UINT32_MAX;
  uint32_t normal_samp = UINT32_MAX;
};

static_assert(sizeof(RtInstanceGpuData) == 304);

struct SceneRayTracingData {
  RayTraceBackend active_backend = RayTraceBackend::Software;
  bool hardware_supported = false;
  uint32_t tlas_descriptor = UINT32_MAX;
  GpuAddress tlas_nodes = 0;
  GpuAddress tlas_instance_indices = 0;
  GpuAddress instances_buffer = 0;
  uint32_t instance_count = 0;
  uint32_t total_triangles = 0;
};

class RayTracingScenePlugin final: public Plugin {
public:
  RayTracingScenePlugin();
  ~RayTracingScenePlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
