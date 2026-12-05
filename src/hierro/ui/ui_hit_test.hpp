#pragma once

#include "hierro/ui/ui_draw_list.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace hierro {

struct UiHitRegion {
  uint64_t id = 0;
  int32_t z_layer = ui_layer::kContent;
  UiRect bounds {};
  glm::vec4 corner_radii { 0.f };
  UiRect clip {}; // zero width or height means no clipping
  bool opaque_to_pointer = true;
};

struct UiHitTestQueue {
  std::vector<UiHitRegion> regions;

  void clear() {
    this->regions.clear();
  }

  void submit(UiHitRegion region) {
    this->regions.push_back(region);
  }

  // Highest z_layer wins; within one layer the newest submission wins.
  std::optional<uint64_t> hit_test(glm::vec2 point) const {
    std::vector<size_t> order(this->regions.size());
    for (size_t i = 0; i < order.size(); ++i) {
      order[i] = i;
    }
    std::sort(order.begin(), order.end(), [this](size_t a, size_t b) {
      if (this->regions[a].z_layer != this->regions[b].z_layer) {
        return this->regions[a].z_layer > this->regions[b].z_layer;
      }
      return a > b;
    });
    for (const size_t index : order) {
      const auto& region = this->regions[index];
      if (!region.opaque_to_pointer) {
        continue;
      }
      if (
        region.clip.width != 0 && region.clip.height != 0
        && (point.x < float(region.clip.x) || point.y < float(region.clip.y)
            || point.x > float(region.clip.x + int32_t(region.clip.width))
            || point.y > float(region.clip.y + int32_t(region.clip.height)))
      ) {
        continue;
      }
      if (rounded_rect_contains(region.bounds, region.corner_radii, point)) {
        return region.id;
      }
    }
    return std::nullopt;
  }

  static bool rounded_rect_contains(UiRect rect, glm::vec4 corner_radii, glm::vec2 point) {
    if (rect.width == 0 || rect.height == 0) {
      return false;
    }
    const glm::vec2 half_size(float(rect.width) * 0.5f, float(rect.height) * 0.5f);
    const glm::vec2 center(float(rect.x) + half_size.x, float(rect.y) + half_size.y);
    const glm::vec2 p = point - center;
    if (std::abs(p.x) > half_size.x || std::abs(p.y) > half_size.y) {
      return false;
    }
    const float radius = std::clamp(
      (p.x >= 0.f) ? ((p.y >= 0.f) ? corner_radii.z : corner_radii.y)
                   : ((p.y >= 0.f) ? corner_radii.w : corner_radii.x),
      0.f,
      std::min(half_size.x, half_size.y)
    );
    const glm::vec2 q = glm::abs(p) - half_size + glm::vec2(radius);
    const float distance =
      std::min(std::max(q.x, q.y), 0.f) + glm::length(glm::max(q, glm::vec2(0.f))) - radius;
    return distance <= 0.f;
  }
};

} // namespace hierro
