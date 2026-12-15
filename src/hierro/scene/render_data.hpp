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
  BufferId phase1_buffer_id = INVALID_BUFFER_ID;
  BufferId phase2_buffer_id = INVALID_BUFFER_ID;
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
  ImageId hdr_color = INVALID_IMAGE_ID;
  ImageId main_depth = INVALID_IMAGE_ID;
  ImageId msaa_color = INVALID_IMAGE_ID;
  ImageId g_albedo = INVALID_IMAGE_ID;
  ImageId g_normal = INVALID_IMAGE_ID;
  ImageId g_material = INVALID_IMAGE_ID;
  ImageId ao_raw = INVALID_IMAGE_ID;
  ImageId ao_filtered = INVALID_IMAGE_ID;
  ImageId contact_shadow = INVALID_IMAGE_ID;
  ImageId ssr_raw = INVALID_IMAGE_ID;
  ImageId ssgi_raw = INVALID_IMAGE_ID;
  ImageId final_color = INVALID_IMAGE_ID;

  std::vector<ImageId> shadow_maps;
  std::vector<ImageId> hiz;
  std::vector<ImageId> hiz_prev;

  std::vector<BufferId> clustered_lights;
  BufferId cluster_grid = INVALID_BUFFER_ID;
  BufferId cluster_indices = INVALID_BUFFER_ID;
  std::vector<BufferId> hiz_cull_buffers;

  PassId main_pass = INVALID_PASS_ID;
  PassId main_phase2_pass = INVALID_PASS_ID;
  PassId deferred_lighting_pass = INVALID_PASS_ID;
  PassId skybox_pass = INVALID_PASS_ID;
  PassId transparent_pass = INVALID_PASS_ID;
  PassId hiz_cull_phase1_pass = INVALID_PASS_ID;
  PassId hiz_cull_phase2_pass = INVALID_PASS_ID;

  std::vector<PassId> hiz_passes;
  std::vector<PassId> shadow_passes;

  PassId effects_3d_pass = INVALID_PASS_ID;
  PassId contact_shadows_pass = INVALID_PASS_ID;
  PassId gtao_pass = INVALID_PASS_ID;
  PassId gtao_blur_pass = INVALID_PASS_ID;
  PassId taa_resolve_pass = INVALID_PASS_ID;
  PassId taa_copy_history_pass = INVALID_PASS_ID;
  PassId ssr_rt_fallback_pass = INVALID_PASS_ID;
  PassId ssgi_rt_fallback_pass = INVALID_PASS_ID;
  PassId ssr_trace_pass = INVALID_PASS_ID;
  PassId ssr_denoise_pass = INVALID_PASS_ID;
  PassId ssr_composite_pass = INVALID_PASS_ID;
  PassId ssgi_trace_pass = INVALID_PASS_ID;
  PassId ssgi_denoise_pass = INVALID_PASS_ID;
  PassId ssgi_composite_pass = INVALID_PASS_ID;
  PassId bloom_prefilter_pass = INVALID_PASS_ID;
};

} // namespace hierro
