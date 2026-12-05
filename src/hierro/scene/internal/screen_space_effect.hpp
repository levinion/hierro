#pragma once

#include "hierro/render/render_graph.hpp"
#include "hierro/scene/render_data.hpp"
#include <optional>

namespace hierro::scene_internal {

inline bool screen_space_effect_blocked_by_msaa(const RenderGraph& graph) {
  return graph.find_image(std::string(graph_slots::kMsaaColor)).has_value();
}

inline bool screen_space_effect_supported(
  const RenderGraph& graph,
  std::optional<ImageId> input,
  std::optional<ImageId> depth,
  std::optional<ImageId> hiz,
  bool require_hiz = true
) {
  return input && depth && (!require_hiz || hiz) && *input != SWAPCHAIN_ID
    && !screen_space_effect_blocked_by_msaa(graph);
}

} // namespace hierro::scene_internal
