#pragma once

#include "hierro/core/types.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <glm/glm.hpp>

namespace hierro::scene_internal {

// Shared by forward and deferred lighting UBOs.
struct alignas(16) CascadeUboData {
  std::array<glm::mat4, FrameShadowCascades::kMaxCascades> view_proj {};
  std::array<float, FrameShadowCascades::kMaxCascades> splits {};
  std::array<float, FrameShadowCascades::kMaxCascades> texel_scale {};
  std::array<float, FrameShadowCascades::kMaxCascades> inv_resolution {};
  std::array<uint32_t, FrameShadowCascades::kMaxCascades> shadow_tex { UINT32_MAX,
                                                                       UINT32_MAX,
                                                                       UINT32_MAX,
                                                                       UINT32_MAX };
  std::array<uint32_t, FrameShadowCascades::kMaxCascades> shadow_samp { UINT32_MAX,
                                                                        UINT32_MAX,
                                                                        UINT32_MAX,
                                                                        UINT32_MAX };
  uint32_t count = 0;
  float blend = 0.1f;
  uint32_t debug = 0;
};

static_assert(sizeof(CascadeUboData) == 352);

inline void fill_cascade_ubo(
  CascadeUboData& out,
  const FrameShadowCascades* cascades,
  uint32_t active_cascades,
  const std::array<uint32_t, FrameShadowCascades::kMaxCascades>& resolutions,
  const std::array<SampledImage, FrameShadowCascades::kMaxCascades>& shadows
) {
  out.count = active_cascades;
  if (!cascades) {
    return;
  }
  out.blend = cascades->blend;
  out.debug = cascades->debug ? 1u : 0u;
  const float base_texel = std::max(cascades->world_texel[0], 1e-6f);
  for (uint32_t i = 0; i < active_cascades && i < FrameShadowCascades::kMaxCascades; ++i) {
    out.view_proj[i] = cascades->view_proj[i];
    out.splits[i] = cascades->split_depths[i];
    out.texel_scale[i] = cascades->world_texel[i] / base_texel;
    out.inv_resolution[i] = 1.f / float(std::max(resolutions[i], 1u));
    out.shadow_tex[i] = shadows[i].image;
    out.shadow_samp[i] = shadows[i].sampler;
  }
}

} // namespace hierro::scene_internal
