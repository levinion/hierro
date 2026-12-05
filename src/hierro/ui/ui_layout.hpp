#pragma once

#include "hierro/ui/ui_draw_list.hpp"
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <glm/glm.hpp>

namespace hierro {

enum class UiLayoutDir : uint8_t { Row, Column, Stack };
enum class UiAlign : uint8_t { Start, Center, End, Stretch };

struct UiSize {
  float px = 0.f;
  float flex = 0.f;
  bool auto_size = false;

  static constexpr UiSize fixed(float value) {
    return UiSize { value, 0.f, false };
  }

  static constexpr UiSize grow(float weight = 1.f) {
    return UiSize { 0.f, weight, false };
  }

  static constexpr UiSize fit() {
    return UiSize { 0.f, 0.f, true };
  }
};

struct UiEdges {
  float left = 0.f;
  float top = 0.f;
  float right = 0.f;
  float bottom = 0.f;

  static constexpr UiEdges all(float value) {
    return UiEdges { value, value, value, value };
  }

  static constexpr UiEdges symmetric(float horizontal, float vertical) {
    return UiEdges { horizontal, vertical, horizontal, vertical };
  }
};

struct UiLayoutNode {
  uint64_t id = 0;
  UiLayoutDir dir = UiLayoutDir::Column;
  UiAlign align = UiAlign::Start;
  UiEdges padding {};
  float gap = 0.f;
  UiSize width {};
  UiSize height {};
  std::vector<UiLayoutNode> children;
};

// Single-pass, viewport-driven layout for HUD panels and title bars. The root
// is placed at the viewport (or its explicit fixed extent) and every child gets
// a rounded pixel-space UiRect in the returned map.
std::unordered_map<uint64_t, UiRect> solve_ui_layout(const UiLayoutNode& root, UiRect viewport);

} // namespace hierro
