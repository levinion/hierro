#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <glm/glm.hpp>

namespace hierro {

struct Color {
  float r = 0.f;
  float g = 0.f;
  float b = 0.f;
  float a = 1.f;

  bool operator==(const Color&) const = default;

  static Color from_rgba(float r, float g, float b, float a = 1.f) {
    return Color { r, g, b, a };
  }

  static Color from_rgba8(uint32_t rgba) {
    constexpr float kScale = 1.f / 255.f;
    return Color {
      float((rgba >> 24u) & 0xffu) * kScale,
      float((rgba >> 16u) & 0xffu) * kScale,
      float((rgba >> 8u) & 0xffu) * kScale,
      float(rgba & 0xffu) * kScale,
    };
  }

  static std::optional<Color> from_hex(std::string_view hex) {
    if (hex.size() != 7 && hex.size() != 9) {
      return std::nullopt;
    }
    if (hex.front() != '#') {
      return std::nullopt;
    }
    const auto digit = [](char value) -> int {
      if (value >= '0' && value <= '9') {
        return value - '0';
      }
      if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
      }
      if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
      }
      return -1;
    };
    uint32_t rgba = 0;
    for (size_t i = 1; i < hex.size(); ++i) {
      const int nibble = digit(hex[i]);
      if (nibble < 0) {
        return std::nullopt;
      }
      rgba = (rgba << 4u) | static_cast<uint32_t>(nibble);
    }
    if (hex.size() == 7) {
      rgba = (rgba << 8u) | 0xffu;
    }
    return Color::from_rgba8(rgba);
  }

  uint32_t to_rgba8() const {
    const auto channel = [](float value) -> uint32_t {
      if (!(value > 0.f)) {
        return 0u;
      }
      if (value >= 1.f) {
        return 255u;
      }
      return static_cast<uint32_t>(value * 255.f + 0.5f);
    };
    return (channel(this->r) << 24u) | (channel(this->g) << 16u) | (channel(this->b) << 8u)
      | channel(this->a);
  }

  glm::vec4 to_vec4() const {
    return glm::vec4 { this->r, this->g, this->b, this->a };
  }

  std::array<float, 4> to_array() const {
    return { this->r, this->g, this->b, this->a };
  }

  Color with_alpha(float alpha) const {
    return Color { this->r, this->g, this->b, alpha };
  }

  static Color white() {
    return Color { 1.f, 1.f, 1.f, 1.f };
  }

  static Color black() {
    return Color { 0.f, 0.f, 0.f, 1.f };
  }

  static Color transparent() {
    return Color { 0.f, 0.f, 0.f, 0.f };
  }
};

} // namespace hierro
