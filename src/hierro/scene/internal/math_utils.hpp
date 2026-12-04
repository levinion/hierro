#pragma once

#include <array>
#include <glm/glm.hpp>

namespace hierro::scene_internal {

inline glm::vec4 matrix_row(const glm::mat4& matrix, int row) {
  return glm::vec4(matrix[0][row], matrix[1][row], matrix[2][row], matrix[3][row]);
}

inline std::array<glm::vec4, 6> extract_frustum_planes(const glm::mat4& view_proj) {
  std::array<glm::vec4, 6> planes {
    matrix_row(view_proj, 2), // near, Vulkan [0, 1] depth
    matrix_row(view_proj, 3) - matrix_row(view_proj, 2), // far
    matrix_row(view_proj, 3) + matrix_row(view_proj, 0), // left
    matrix_row(view_proj, 3) - matrix_row(view_proj, 0), // right
    matrix_row(view_proj, 3) + matrix_row(view_proj, 1), // bottom
    matrix_row(view_proj, 3) - matrix_row(view_proj, 1), // top
  };
  for (auto& plane : planes) {
    const float length = glm::length(glm::vec3(plane));
    if (length > 1e-8f) {
      plane /= length;
    }
  }
  return planes;
}

inline bool
sphere_in_frustum(const std::array<glm::vec4, 6>& planes, const glm::vec3& center, float radius) {
  for (const auto& plane : planes) {
    if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) {
      return false;
    }
  }
  return true;
}

inline glm::vec4 normalized_light_direction(const glm::vec3& direction) {
  const float length_sq = glm::dot(direction, direction);
  const glm::vec3 value =
    length_sq > 0.000001f ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
  return glm::vec4(value, 0.f);
}

} // namespace hierro::scene_internal
