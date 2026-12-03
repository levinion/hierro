#pragma once

#include "hierro/core/handle.hpp"
#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>

namespace hierro {

struct Name {
  std::string value;
};

struct Transform {
  glm::vec3 position { 0.f };
  glm::quat rotation { 1.f, 0.f, 0.f, 0.f };
  glm::vec3 scale { 1.f };

  glm::mat4 matrix() const {
    return glm::translate(glm::mat4(1.f), position) * glm::mat4_cast(rotation)
      * glm::scale(glm::mat4(1.f), scale);
  }

  static Transform looking_at(glm::vec3 eye, glm::vec3 target, glm::vec3 up = { 0.f, 1.f, 0.f }) {
    Transform transform;
    transform.position = eye;
    transform.rotation = glm::quat_cast(glm::inverse(glm::lookAt(eye, target, up)));
    return transform;
  }
};

struct Parent {
  entt::entity entity = entt::null;
};

struct WorldTransform {
  glm::mat4 matrix { 1.f };
};

struct MeshRenderer {
  MeshHandle mesh;
  TextureHandle albedo;
  glm::vec4 base_color { 1.f };
  bool visible = true;
};

struct Camera {
  float fov_y_deg = 45.f;
  float near_plane = 0.1f;
  float far_plane = 100.f;
  bool active = true;

  glm::mat4 projection(float aspect) const {
    const float safe_aspect = aspect > 0.f ? aspect : 1.f;
    auto proj = glm::perspective(glm::radians(fov_y_deg), safe_aspect, near_plane, far_plane);
    proj[1][1] *= -1.f; // Vulkan clip-space Y points down.
    return proj;
  }
};

struct DirectionalLight {
  glm::vec3 direction { 0.f, -1.f, -1.f };
  glm::vec3 color { 1.f };
  float intensity = 1.f;
};

} // namespace hierro
