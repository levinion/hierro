#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene/extract.hpp"
#include <cstdint>
#include <span>
#include <vector>

namespace hierro {

class Buffer;
class RenderContext;
class World;

namespace scene_internal {

  struct ForwardPbrDrawOptions {
    const std::vector<DrawItem>& draws;
    // Optional index list into `draws`. When null, every draw is considered.
    const std::vector<uint32_t>* indices = nullptr;
    bool cull_frustum = false;
    bool filter_layers = false;
    bool draw_transparent = false;
    bool apply_tonemap = false;
    bool use_clustered_lights = true;
    bool use_gpu_driven = false;
    bool gpu_phase2 = false;
    bool use_all_draws = false;
    std::span<const ImageId> shadow_maps {};
    std::span<const uint32_t> shadow_resolutions {};
  };

  hierro::Status draw_forward_pbr(
    RenderContext& ctx,
    World& world,
    const FrameCamera& camera,
    Pipeline* opaque_pipeline,
    Pipeline* mask_pipeline,
    Pipeline* blend_pipeline,
    const ForwardPbrDrawOptions& options
  );

  // Shared skybox submission used by the primary and offscreen camera paths.
  // Reads Skybox and EnvironmentMap from camera.entity.
  hierro::Status
  draw_skybox(RenderContext& ctx, World& world, const FrameCamera& camera, bool apply_tonemap);

} // namespace scene_internal
} // namespace hierro
