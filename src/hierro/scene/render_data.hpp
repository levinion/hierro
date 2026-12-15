#pragma once

#include "hierro/core/types.hpp"
#include "hierro/render/render_targets.hpp"
#include "hierro/render/texture.hpp"
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

struct MainRendererPluginMarker {};
struct OcclusionCullingPluginMarker {};

class Buffer;

struct GpuIndirectDraws {
  const Buffer* phase1_commands = nullptr;
  const Buffer* phase2_commands = nullptr;
  BufferId phase1_buffer_id = BufferId{};
  BufferId phase2_buffer_id = BufferId{};
  const Buffer* phase1_counts = nullptr;
  const Buffer* phase2_counts = nullptr;
  BufferId phase1_counts_id = BufferId{};
  BufferId phase2_counts_id = BufferId{};
  // Per-cascade shadow compaction buffers (up to kMaxShadowCascades).
  std::array<const Buffer*, 4> shadow_commands {};
  std::array<const Buffer*, 4> shadow_counts {};
  uint32_t opaque_command_offset = 0;
  uint32_t mask_command_offset = 0;
  uint32_t opaque_count_offset = 0;
  uint32_t mask_count_offset = 0;
  uint32_t shadow_cascade_count = 0;
  uint32_t max_draws = 0;
  bool active = false;
};

struct FrameShadowCascades {
  static constexpr uint32_t kMaxCascades = 4;
  uint32_t count = 0;
  std::array<glm::mat4, kMaxCascades> view_proj {};
  std::array<float, kMaxCascades> split_depths {};
  std::array<float, kMaxCascades> world_texel {};
  float blend = 0.1f;
  bool debug = false;
};

struct FrameClusteredLights {
  static constexpr uint32_t kGridX = 16;
  static constexpr uint32_t kGridY = 9;
  static constexpr uint32_t kGridZ = 24;
  static constexpr uint32_t kMaxLightsPerCluster = 32;

  GpuAddress lights_buffer = 0;
  GpuAddress cluster_grid = 0;
  GpuAddress light_indices = 0;
  uint32_t light_count = 0;
  float z_scale = 0.f;
  float z_bias = 0.f;
  bool valid = false;
};

struct FrameEnvironmentMap {
  TextureHandles cubemap {};
  std::array<glm::vec4, 9> sh_irradiance {};
  float max_mip = 0.f;
  float intensity = 1.f;
  glm::vec4 rotation { 1.f, 0.f, 0.f, 0.f };
  bool valid = false;
};

struct SceneTargets {
  ImageId hdr_color = ImageId{};
  ImageId main_depth = ImageId{};
  ImageId msaa_color = ImageId{};
  ImageId g_albedo = ImageId{};
  ImageId g_normal = ImageId{};
  ImageId g_material = ImageId{};
  ImageId ao_raw = ImageId{};
  ImageId ao_filtered = ImageId{};
  ImageId contact_shadow = ImageId{};
  ImageId ssr_raw = ImageId{};
  ImageId ssgi_raw = ImageId{};
  ImageId final_color = ImageId{};

  std::vector<ImageId> shadow_maps;
  std::vector<ImageId> hiz;
  std::vector<ImageId> hiz_prev;

  std::vector<BufferId> clustered_lights;
  BufferId cluster_grid = BufferId{};
  BufferId cluster_indices = BufferId{};
  std::vector<BufferId> hiz_cull_buffers;

  PassId main_pass = PassId{};
  PassId main_phase2_pass = PassId{};
  PassId deferred_lighting_pass = PassId{};
  PassId skybox_pass = PassId{};
  PassId transparent_pass = PassId{};
  PassId hiz_cull_phase1_pass = PassId{};
  PassId hiz_cull_phase2_pass = PassId{};

  std::vector<PassId> hiz_passes;
  std::vector<PassId> shadow_passes;

  PassId effects_3d_pass = PassId{};
  PassId contact_shadows_pass = PassId{};
  PassId gtao_pass = PassId{};
  PassId gtao_blur_pass = PassId{};
  PassId taa_resolve_pass = PassId{};
  PassId taa_copy_history_pass = PassId{};
  PassId ssr_rt_fallback_pass = PassId{};
  PassId ssgi_rt_fallback_pass = PassId{};
  PassId ssr_trace_pass = PassId{};
  PassId ssr_denoise_pass = PassId{};
  PassId ssr_composite_pass = PassId{};
  PassId ssgi_trace_pass = PassId{};
  PassId ssgi_denoise_pass = PassId{};
  PassId ssgi_composite_pass = PassId{};
  PassId bloom_prefilter_pass = PassId{};
};

} // namespace hierro
