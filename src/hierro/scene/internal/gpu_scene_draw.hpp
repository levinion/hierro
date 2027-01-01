#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/scene/extract.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace hierro {

class World;
class RenderContext;

namespace scene_internal {

// Flat per-frame draw record shared by Forward PBR, Deferred G-Buffer and
// Cascaded Shadows. Layout must match GpuSceneDraw in the Slang shaders.
struct alignas(16) GpuSceneDraw {
  GpuAddress verts = 0;
  GpuAddress indices = 0;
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
  uint32_t pad0 = 0;
  GpuAddress skin_weights_address = 0;
  GpuAddress joint_matrices_address = 0;
};

static_assert(sizeof(GpuSceneDraw) == 272);

// Per-draw GPU culling metadata. Layout must match GpuCullObject in
// hierro_scene_hiz_cull.slang.
struct alignas(16) GpuCullObject {
  glm::vec4 aabb_min { 0.f, 0.f, 0.f, 1.f };
  glm::vec4 aabb_max { 0.f, 0.f, 0.f, 1.f };
  glm::vec4 sphere_center_radius { 0.f };
  uint32_t index_count = 0;
  uint32_t bucket = 2; // 0 = opaque, 1 = mask, 2 = skip/transparent
  uint32_t layers_mask = 0;
  uint32_t flags = 0; // bit 0: bounds valid, bit 1: casts shadows
};

static_assert(sizeof(GpuCullObject) == 64);

struct GpuSceneDrawTableSlot {
  std::vector<GpuSceneDraw> gpu_draws;
  std::vector<glm::mat4> joint_matrices;
  GpuAddress draw_address = 0;
  uint64_t revision = 0;
  uint64_t frame_serial = 0;
  bool valid = false;
};

// Cached per-frame CPU staging for the flat GPU draw table. Populated lazily by
// the first draw pass of the frame so both shadow and color passes share the
// same transient upload.
struct GpuSceneDrawTable {
  GpuSceneDrawTableSlot items;
  GpuSceneDrawTableSlot all_items;
};

hierro::Status prepare_gpu_scene_draws(
  RenderContext& ctx,
  World& world,
  const std::vector<DrawItem>& source,
  bool all_items,
  GpuAddress& out_address,
  uint32_t& out_count
);

void record_gpu_mdi_call(World& world, uint32_t count = 1);

} // namespace scene_internal
} // namespace hierro
