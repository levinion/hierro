#pragma once

#include "hierro/core/types.hpp"
#include "hierro/render/resource_id.hpp"
#include "hierro/render/texture.hpp"
#include <array>
#include <cstdint>
#include <string_view>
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

namespace render_phases {
  inline constexpr int32_t kPrepare = 100; // Cluster cull, HiZ cull reset/phase1
  inline constexpr int32_t kShadow = 200; // Cascaded shadow maps
  inline constexpr int32_t kGBuffer = 300; // Deferred G-Buffer / HiZ build / phase2
  inline constexpr int32_t kPreLighting = 400; // GTAO, ContactShadows
  inline constexpr int32_t kMainOpaque = 500; // Forward PBR / Deferred Lighting / RayTrace
  inline constexpr int32_t kSkybox = 600; // Skybox
  // Transparent PBR, Effects3d, Gizmos3d, and custom materials.
  inline constexpr int32_t kTransparent = 700;
  inline constexpr int32_t kPostLighting = 800; // SSR, SSGI, TAA
  inline constexpr int32_t kPostProcess = 900; // Bloom, Tonemap
  inline constexpr int32_t kUiOverlay = 1000; // UI & Debug Overlay
} // namespace render_phases

namespace graph_slots {
  inline constexpr std::string_view kHdrColor = "scene.main_color";
  inline constexpr std::string_view kMainDepth = "scene.main_depth";
  inline constexpr std::string_view kMsaaColor = "scene.msaa_color";
  inline constexpr std::string_view kGBufferAlbedo = "scene.g_albedo";
  inline constexpr std::string_view kGBufferNormal = "scene.g_normal";
  inline constexpr std::string_view kGBufferMaterial = "scene.g_material";
  inline constexpr std::string_view kAoRaw = "scene.ao.raw";
  inline constexpr std::string_view kAoFiltered = "scene.ao.filtered";
  inline constexpr std::string_view kContactShadow = "scene.contact_shadows";
  inline constexpr std::string_view kHiZPrefix = "scene.hiz.";
  inline constexpr std::string_view kHiZ0 = "scene.hiz.0";
  inline constexpr std::string_view kHiZ1 = "scene.hiz.1";
  inline constexpr std::string_view kSsrRaw = "scene.ssr.raw";
  inline constexpr std::string_view kSsgiRaw = "scene.ssgi.raw";
  inline constexpr std::string_view kPostOutput = "scene.final_color";
} // namespace graph_slots

} // namespace hierro
