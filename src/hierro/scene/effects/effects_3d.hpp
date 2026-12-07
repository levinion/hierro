#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/status.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace hierro {

enum class Particle3dShape : uint8_t {
  SoftCircle = 0,
  Spark = 1,
  Ring = 2,
};

struct Particle3d {
  glm::vec3 position { 0.f };
  glm::vec3 velocity { 0.f };
  float size = 0.1f;
  float stretch = 0.f;
  glm::vec4 color { 1.f };
  float age = 0.f;
  float lifetime = 1.f;
  glm::vec3 gravity { 0.f, -9.8f, 0.f };
  float drag = 0.f;
  Particle3dShape shape = Particle3dShape::SoftCircle;
  bool additive = true;
};

struct Particle3dBurstDesc {
  uint32_t count = 1;
  glm::vec3 position { 0.f };
  glm::vec3 direction { 0.f, 1.f, 0.f };
  float spread_rad = 0.35f;
  float speed_min = 1.f;
  float speed_max = 2.f;
  float lifetime_min = 0.4f;
  float lifetime_max = 1.f;
  float size = 0.12f;
  float stretch = 0.02f;
  glm::vec4 color { 1.f };
  Particle3dShape shape = Particle3dShape::SoftCircle;
  glm::vec3 gravity { 0.f, -9.8f, 0.f };
  float drag = 0.f;
  bool additive = true;
};

// CPU-resident particle store. Effects3dPlugin advances it every frame and
// renders all live particles with instanced draws.
struct Particle3dQueue {
  std::vector<Particle3d> particles;
  uint32_t random_state = 0x9e3779b9u;

  void emit(const Particle3d& particle);
  void burst(const Particle3dBurstDesc& desc);
  void burst(glm::vec3 position, uint32_t count, const Particle3dBurstDesc& desc = {});
  void burst(
    glm::vec3 position,
    uint32_t count,
    glm::vec4 color,
    float speed = 1.f,
    float lifetime = 1.f,
    float size = 0.1f,
    Particle3dShape shape = Particle3dShape::SoftCircle,
    bool additive = true
  );
  void update(float delta_seconds);
  void clear();

  size_t active_count() const {
    return this->particles.size();
  }
};

struct Particle3dEmitter {
  bool active = true;
  float emit_rate = 0.f;
  uint32_t max_particles = 512;
  float lifetime_min = 0.4f;
  float lifetime_max = 1.f;
  float speed_min = 1.f;
  float speed_max = 2.f;
  glm::vec3 direction { 0.f, 1.f, 0.f };
  float spread_rad = 0.35f;
  float size = 0.12f;
  float stretch = 0.02f;
  glm::vec4 color_start { 1.f };
  Particle3dShape shape = Particle3dShape::SoftCircle;
  glm::vec3 gravity { 0.f, -9.8f, 0.f };
  float drag = 0.f;
  bool additive = true;
  uint32_t pending_burst = 0;

  void burst(uint32_t count);
};

struct Particle3dEmitterRuntime {
  float spawn_accumulator = 0.f;
};

struct Ribbon3dPoint {
  glm::vec3 position { 0.f };
  float width = 0.1f;
  glm::vec4 color { 1.f };
};

// GPU-ready CPU vertex for a triangle-list ribbon band.
struct Ribbon3dVertex {
  glm::vec3 position { 0.f };
  float pad0 = 0.f;
  glm::vec4 color { 1.f };
  glm::vec2 uv { 0.f };
  glm::vec2 pad1 { 0.f };
};

struct Ribbon3d {
  std::vector<Ribbon3dPoint> points;
  bool additive = true;
  float age = 0.f;
  float lifetime = 0.f; // <= 0 means a one-frame transient ribbon.
  uint32_t id = 0;
};

struct Ribbon3dQueue {
  std::vector<Ribbon3d> ribbons;

  void push_ribbon(std::span<const Ribbon3dPoint> points, bool additive = true);
  uint32_t push_ribbon(std::span<const Ribbon3dPoint> points, float lifetime, bool additive = true);
  void update(float delta_seconds);
  void clear();
  void clear_transient();
  void build_all(glm::vec3 camera_position, bool additive, std::vector<Ribbon3dVertex>& out) const;

  // Expands a control polygon into a camera-facing triangle-list band. Fewer
  // than two points or degenerate tangents are handled safely.
  static void build_vertices(
    std::span<const Ribbon3dPoint> points,
    glm::vec3 camera_position,
    std::vector<Ribbon3dVertex>& out
  );

private:
  static void append_vertices(
    std::span<const Ribbon3dPoint> points,
    glm::vec3 camera_position,
    float fade,
    std::vector<Ribbon3dVertex>& out
  );

  uint32_t next_id_ = 1;
};

struct Effects3dStats {
  uint32_t active_particles = 0;
  uint32_t ribbon_vertices = 0;
  uint32_t particle_draws = 0;
  uint32_t ribbon_draws = 0;
};

class Effects3dPlugin final: public Plugin {
public:
  Effects3dPlugin();
  ~Effects3dPlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<std::string_view> after_slots() const override;
  std::optional<std::string_view> slot() const override;
  hierro::Status build(App& app) override;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
