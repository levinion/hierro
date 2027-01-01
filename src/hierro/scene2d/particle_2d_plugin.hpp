#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/scene2d/components_2d.hpp"
#include "hierro/scene2d/sprite_2d_plugin.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <string_view>
#include <vector>

namespace hierro {

struct Particle2d {
  glm::vec2 position { 0.f };
  glm::vec2 velocity { 0.f };
  float age = 0.f;
  float lifetime = 1.f;
};

struct ParticleEmitter2d {
  bool active = true;
  float emit_rate = 30.f;
  uint32_t max_particles = 1024;
  float lifetime_min = 0.4f;
  float lifetime_max = 1.0f;
  float speed_min = 20.f;
  float speed_max = 80.f;
  float direction_rad = 0.f;
  float spread_rad = 6.283185f;
  glm::vec2 gravity { 0.f, -50.f };
  float damping = 0.f;
  glm::vec4 start_color { 1.f };
  glm::vec4 end_color { 1.f, 1.f, 1.f, 0.f };
  float start_size = 8.f;
  float end_size = 2.f;
  BlendMode blend = BlendMode::eAdditive;
  float z_order = 1.f;
  Handle<TextureAsset> texture {};

  void burst(uint32_t count);

  uint32_t pending_burst = 0;
};

struct Particle2dRuntime {
  std::vector<Particle2d> particles;
  float spawn_accumulator = 0.f;
  uint32_t random_state = 0x9e3779b9u;
};

class Particle2dPlugin final: public Plugin {
public:
  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
