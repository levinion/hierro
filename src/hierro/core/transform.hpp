#pragma once

#include <cstdint>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace hierro {

struct Transform {
  glm::vec3 position { 0.f };
  glm::quat rotation { 1.f, 0.f, 0.f, 0.f };
  glm::vec3 scale { 1.f };

  glm::mat4 matrix() const {
    return glm::translate(glm::mat4(1.f), position) * glm::mat4_cast(rotation)
      * glm::scale(glm::mat4(1.f), scale);
  }

  static Transform from_xyz(float x, float y, float z) {
    return Transform { .position = { x, y, z } };
  }

  static Transform from_xy(float x, float y, float z = 0.f) {
    return Transform { .position = { x, y, z } };
  }

  static Transform from_translation(glm::vec3 value) {
    return Transform { .position = value };
  }

  static Transform from_scale(glm::vec3 value) {
    return Transform { .scale = value };
  }

  static Transform from_scale(float uniform) {
    return Transform { .scale = { uniform, uniform, uniform } };
  }

  Transform with_translation(glm::vec3 value) const {
    auto result = *this;
    result.position = value;
    return result;
  }

  Transform with_rotation(glm::quat value) const {
    auto result = *this;
    result.rotation = value;
    return result;
  }

  Transform with_rotation_z(float radians) const {
    auto result = *this;
    result.rotation = glm::angleAxis(radians, glm::vec3(0.f, 0.f, 1.f));
    return result;
  }

  Transform with_scale(glm::vec3 value) const {
    auto result = *this;
    result.scale = value;
    return result;
  }

  Transform with_scale_xy(float sx, float sy) const {
    auto result = *this;
    result.scale.x = sx;
    result.scale.y = sy;
    return result;
  }

  Transform with_scale(float uniform) const {
    return this->with_scale({ uniform, uniform, uniform });
  }

  glm::vec2 xy() const {
    return { position.x, position.y };
  }

  float rotation_z() const {
    float angle = 2.f * glm::atan(rotation.z, rotation.w);
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kTau = 2.f * kPi;
    while (angle > kPi) {
      angle -= kTau;
    }
    while (angle < -kPi) {
      angle += kTau;
    }
    return angle;
  }

  static Transform looking_at(glm::vec3 eye, glm::vec3 target, glm::vec3 up = { 0.f, 1.f, 0.f }) {
    Transform transform;
    transform.position = eye;
    transform.rotation = glm::quat_cast(glm::inverse(glm::lookAt(eye, target, up)));
    return transform;
  }
};

struct GlobalTransform {
  glm::mat4 matrix { 1.f };
};

enum class Visibility : uint8_t {
  Inherited = 0,
  Hidden = 1,
  Visible = 2,
};

struct InheritedVisibility {
  bool visible = true;
};

struct RenderLayers {
  uint32_t mask = 1u; // Default layer 0.

  static constexpr RenderLayers layer(uint32_t index) {
    return index < 32 ? RenderLayers { 1u << index } : RenderLayers { 0u };
  }

  static constexpr RenderLayers all() {
    return RenderLayers { 0xFFFFFFFFu };
  }

  constexpr RenderLayers with(uint32_t index) const {
    return index < 32 ? RenderLayers { mask | (1u << index) } : *this;
  }

  constexpr RenderLayers without(uint32_t index) const {
    return index < 32 ? RenderLayers { mask & ~(1u << index) } : *this;
  }

  constexpr bool intersects(RenderLayers other) const {
    return (mask & other.mask) != 0u;
  }
};

} // namespace hierro
