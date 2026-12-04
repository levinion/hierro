#pragma once

#include "hierro/core/input.hpp"
#include "hierro/render/texture.hpp"
#include <algorithm>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace hierro {

// Open integer Z-layer anchors for HUDs, Wayland layers and debug overlays.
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
};

struct UiRect {
  int32_t x = 0;
  int32_t y = 0;
  uint32_t width = 0;
  uint32_t height = 0;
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
  uint32_t flags = 0;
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

  void clear() {
    batches.clear();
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
