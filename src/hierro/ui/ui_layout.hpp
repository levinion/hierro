#pragma once

#include <cstdint>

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

} // namespace hierro
