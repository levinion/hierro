#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/rhi/resource_id.hpp"
#include "hierro/scene2d/sprite_2d_plugin.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <vector>

namespace hierro {

struct alignas(16) Gizmo2dVertex {
  glm::vec2 position { 0.f };
  glm::vec2 pad { 0.f };
  glm::vec4 color { 1.f };
};

static_assert(sizeof(Gizmo2dVertex) == 32);

struct Gizmos2d {
  std::vector<Gizmo2dVertex> vertices;

  void line(glm::vec2 a, glm::vec2 b, glm::vec4 color = { 1.f, 1.f, 1.f, 1.f });
  void rect(glm::vec2 center, glm::vec2 size, glm::vec4 color = { 1.f, 1.f, 1.f, 1.f });
  void circle(
    glm::vec2 center,
    float radius,
    glm::vec4 color = { 1.f, 1.f, 1.f, 1.f },
    uint32_t segments = 24
  );
  void grid(glm::vec2 origin, glm::ivec2 cells, float cell_size, glm::vec4 color);
};

struct Gizmos2dConfig {
  ImageId target = ImageId::swapchain();
  std::filesystem::path shader_path = "shaders/hierro_gizmo_2d.spv";
};

class Gizmos2dPlugin final: public Plugin {
public:
  explicit Gizmos2dPlugin(Gizmos2dConfig config = {});
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  Gizmos2dConfig config_;
};

} // namespace hierro
