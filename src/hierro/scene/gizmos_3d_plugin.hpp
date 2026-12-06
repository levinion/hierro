#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/scene/render_data.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct alignas(16) Gizmo3dVertex {
  glm::vec3 position { 0.f };
  float pad = 0.f;
  glm::vec4 color { 1.f };
};

static_assert(sizeof(Gizmo3dVertex) == 32);

struct Gizmos3d {
  std::vector<Gizmo3dVertex> vertices;

  void line(glm::vec3 a, glm::vec3 b, glm::vec4 color = { 1.f, 1.f, 1.f, 1.f });
  void ray(glm::vec3 origin, glm::vec3 dir, float length, glm::vec4 color);
  void aabb(glm::vec3 min_p, glm::vec3 max_p, glm::vec4 color = { 0.3f, 0.9f, 1.f, 1.f });
  void sphere(glm::vec3 center, float radius, glm::vec4 color, uint32_t segments = 24);
  void axes(glm::vec3 origin, float length = 1.f);
  void grid(glm::vec3 origin, int half_extents, float spacing, glm::vec4 color);
};

struct Gizmos3dConfig {
  std::string color_target_name = std::string(graph_slots::kHdrColor);
  std::string depth_target_name = std::string(graph_slots::kMainDepth);
  std::filesystem::path shader_path = "shaders/hierro_gizmo_3d.spv";
};

class Gizmos3dPlugin final: public Plugin {
public:
  explicit Gizmos3dPlugin(Gizmos3dConfig config = {});
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  hierro::Status build(App& app) override;

private:
  Gizmos3dConfig config_;
};

} // namespace hierro
