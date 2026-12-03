#pragma once

#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/scene/scene.hpp"
#include "hierro/core/status.hpp"
#include <glm/glm.hpp>
#include <vector>

namespace hierro {

struct DrawItem {
  glm::mat4 model { 1.f };
  glm::vec4 base_color { 1.f };
  MeshAddress mesh;
  SampledImage albedo; // { UINT32_MAX, UINT32_MAX } when untextured.
};

struct FrameSceneData {
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::vec3 camera_pos { 0.f };
  glm::vec3 light_dir { 0.f, -1.f, -1.f };
  glm::vec3 light_color { 1.f };
  float light_intensity = 1.f;
  std::vector<DrawItem> draws;
};

hierro::StatusOr<FrameSceneData>
extract_scene(entt::registry& registry, ResourceManager& resources, float aspect_ratio);
hierro::StatusOr<FrameSceneData>
extract_scene(Scene& scene, ResourceManager& resources, float aspect_ratio);

} // namespace hierro
