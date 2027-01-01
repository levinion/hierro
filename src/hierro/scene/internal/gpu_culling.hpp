#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene/internal/gpu_scene_draw.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace hierro {

class App;
class World;
class RenderGraph;
class RenderContext;
struct SceneTargets;

namespace scene_internal {

struct GpuCullScope {
  std::unique_ptr<Buffer> commands;
  std::unique_ptr<Buffer> counts;
  BufferId commands_id { };
  BufferId counts_id { };
  PassId reset_pass { };
  PassId cull_pass { };
};

struct GpuCullBucketCounts {
  uint32_t opaque = 0;
  uint32_t mask = 0;
  uint32_t shadow_opaque = 0;
  uint32_t shadow_mask = 0;
};

struct GpuCullingState {
  uint32_t max_draws = 8192;
  uint32_t object_count = 0;
  uint32_t opaque_count = 0;
  uint32_t mask_count = 0;
  uint32_t shadow_opaque_count = 0;
  uint32_t shadow_mask_count = 0;
  uint32_t shadow_cascade_count = 0;
  bool created = false;
  bool enabled = false;
  bool active = false;
  bool fallback_clear_commands = false;
  bool hiz_available = false;
  bool hiz_active = false;
  bool hiz_history_valid = false;
  uint32_t hiz_prev_width = 0;
  uint32_t hiz_prev_height = 0;
  glm::mat4 prev_view_proj { 1.f };
  std::array<ImageId, 6> hiz {};
  std::array<ImageId, 6> hiz_prev {};
  GpuAddress objects_address = 0;
  uint64_t objects_frame_serial = 0;
  std::unique_ptr<Buffer> visibility;
  BufferId visibility_id { };
  std::unique_ptr<Buffer> stats;
  BufferId stats_id { };
  std::vector<GpuCullObject> packed_objects;
  GpuCullScope main_phase1;
  GpuCullScope main_phase2;
  std::array<GpuCullScope, 4> shadow {};
  uint32_t frame_mdi_calls = 0;
  std::string shader_path = "shaders/hierro_scene_hiz_cull.spv";
};

struct GpuCullingSystemsMarker {};

enum class GpuCullPass { eMainPhase1, eMainPhase2, eShadow };

GpuCullBucketCounts count_gpu_cull_buckets(
  std::span<const GpuCullObject> objects,
  uint32_t max_draws
);
uint32_t gpu_cull_batch_limit(
  const GpuCullingState& state,
  GpuCullPass pass,
  bool masked,
  uint32_t cascade = 0
);
uint32_t gpu_cull_clear_limit(
  const GpuCullingState& state,
  GpuCullPass pass,
  uint32_t cascade = 0
);

void register_gpu_culling_systems(App& app);
hierro::Status setup_gpu_culling(World& world, RenderGraph& graph, SceneTargets& targets);
hierro::Status record_gpu_cull_reset(
  RenderContext& ctx,
  World& world,
  GpuCullPass pass,
  uint32_t cascade = 0,
  bool reset_stats = false
);
hierro::Status
record_gpu_cull(RenderContext& ctx, World& world, GpuCullPass pass, uint32_t cascade = 0);
hierro::Status update_gpu_culling(World& world);
hierro::Status publish_gpu_culling_stats(World& world);

} // namespace scene_internal
} // namespace hierro
