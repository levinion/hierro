#pragma once

#include "hierro/core/input/input.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/render/rhi/texture.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace hierro {

// Open integer Z-layer anchors for HUDs, Wayland layers and debug overlays.
namespace ui_color {
  inline constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | uint32_t(a);
  }

  inline uint32_t hex(uint32_t rgb, float alpha = 1.f) {
    const auto channel = [](uint32_t value) {
      return static_cast<uint8_t>(value > 255u ? 255u : value);
    };
    return (rgb & 0x00ffffffu) << 8 | channel(static_cast<uint32_t>(alpha * 255.f + 0.5f));
  }

  inline glm::vec4 with_alpha(glm::vec4 color, float alpha) {
    color.a = alpha;
    return color;
  }
} // namespace ui_color

namespace ui_layer {
  inline constexpr int32_t kBackground = -1000;
  inline constexpr int32_t kContent = 0;
  inline constexpr int32_t kFloating = 1000;
  inline constexpr int32_t kOverlay = 2000;
  inline constexpr int32_t kDebug = 3000;
  inline constexpr int32_t kCursor = 4000;
} // namespace ui_layer

enum class UiDrawFlags : uint32_t {
  None = 0,
  SdfText = 1u << 0,
  PremultipliedAlpha = 1u << 1,
  SdfRoundedRect = 1u << 2,
  SdfShadow = 1u << 3,
  TextAlphaMask = 1u << 4,
};

struct UiRect {
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;

  bool operator==(const UiRect&) const = default;
};

struct UiVertex {
  glm::vec2 pos { 0.f };
  glm::vec2 uv { 0.f };
  uint32_t color = 0xffffffffu; // ABGR / RGBA8 packed
};

struct UiDrawCmd {
  uint32_t index_offset = 0;
  uint32_t index_count = 0;
  int32_t vertex_offset = 0;
  UiRect scissor {};
  SampledImage texture {}; // { UINT32_MAX, UINT32_MAX } denotes solid color.
  ImageId graph_image = ImageId{}; // resolved by UiRenderPlugin at execution.
  uint32_t flags = 0;
  // Pixel-space SDF parameters. Kept zero for legacy textured/UI commands.
  glm::vec4 rect_bounds { 0.f }; // x, y, width, height
  glm::vec4 corner_radii { 0.f }; // top-left, top-right, bottom-right, bottom-left
  glm::vec4 border_color { 0.f }; // RGBA [0, 1], sRGB
  float border_width = 0.f;
  float shadow_softness = 0.f;
};

struct UiBlurRegion {
  int32_t z_layer = ui_layer::kOverlay;
  UiRect bounds {};
  glm::vec4 corner_radii { 0.f };
  float radius = 8.f;
  uint32_t tint_rgba = 0x55141820u;
  float border_width = 0.f;
  uint32_t border_rgba = 0;
};

struct UiDrawList {
  std::vector<UiVertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<UiDrawCmd> commands;
};

struct UiLayerBatch {
  int32_t z_layer = ui_layer::kContent;
  UiDrawList list;
};

// Frame-level 2D queue. Any plugin may submit a layer; UiRenderPlugin draws in
// stable ascending z order, preserving submission order within a layer.
struct UiDrawQueue {
  std::vector<UiLayerBatch> batches;
  std::vector<UiBlurRegion> blur_regions;

  void clear() {
    batches.clear();
    blur_regions.clear();
  }

  void submit_blur(UiBlurRegion region) {
    blur_regions.push_back(region);
  }

  void submit(int32_t z_layer, UiDrawList list) {
    if (!list.commands.empty() && !list.vertices.empty() && !list.indices.empty()) {
      batches.push_back(UiLayerBatch { z_layer, std::move(list) });
    }
  }

  void sort() {
    std::stable_sort(
      batches.begin(),
      batches.end(),
      [](const UiLayerBatch& a, const UiLayerBatch& b) { return a.z_layer < b.z_layer; }
    );
  }
};

} // namespace hierro
