#pragma once

#include "hierro/render/resource_id.hpp"
#include <cstdint>
#include <vector>

namespace hierro {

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

// Module-neutral render hand-off resources. UI and debug code can consume these
// without depending on scene or scene2d.
struct RenderOutputs {
  // Final rendered scene color before UI overlays and backdrop blur.
  ImageId scene_color = INVALID_IMAGE_ID;
  // UiRenderPlugin publishes its overlay pass so debug inspectors can attach a
  // dynamic preview read without looking passes up by name.
  PassId ui_overlay_pass = INVALID_PASS_ID;
  // Passes the UI overlay/blur must run after.
  std::vector<PassId> ui_dependencies;
  // Images produced by scene/camera/compute plugins that UI may sample.
  std::vector<ImageId> ui_readable_images;
};

} // namespace hierro
