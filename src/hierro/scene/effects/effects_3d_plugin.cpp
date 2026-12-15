#include "hierro/scene/effects/effects_3d.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/time.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  constexpr float kPi = 3.14159265358979323846f;

  float random_unit(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8u) / 16777216.f;
  }

  glm::vec3 random_unit_vector(uint32_t& state) {
    const float z = random_unit(state) * 2.f - 1.f;
    const float phi = random_unit(state) * 2.f * kPi;
    const float radius = std::sqrt(std::max(0.f, 1.f - z * z));
    return glm::vec3(std::cos(phi) * radius, std::sin(phi) * radius, z);
  }

  glm::vec3 random_spread_direction(uint32_t& state, glm::vec3 direction, float spread_rad) {
    if (glm::length(direction) < 1e-6f) {
      direction = glm::vec3(0.f, 1.f, 0.f);
    }
    direction = glm::normalize(direction);
    const float spread = glm::clamp(spread_rad / kPi, 0.f, 1.f);
    glm::vec3 result = direction + random_unit_vector(state) * spread;
    if (glm::length(result) < 1e-6f) {
      result = random_unit_vector(state);
    }
    return glm::normalize(result);
  }

  struct alignas(16) Effects3dFrameUbo {
    glm::mat4 view_proj { 1.f };
    glm::vec4 camera_right { 1.f, 0.f, 0.f, 0.f };
    glm::vec4 camera_up { 0.f, 1.f, 0.f, 0.f };
    glm::vec4 camera_pos { 0.f };
    glm::vec4 viewport { 1.f, 1.f, 0.f, 0.f };
  };

  static_assert(sizeof(Effects3dFrameUbo) == 128);

  struct alignas(16) Effects3dParticleGpu {
    glm::vec4 position_size { 0.f };
    glm::vec4 color { 1.f };
    glm::vec4 velocity_stretch { 0.f };
    glm::vec4 params { 0.f }; // x = shape, y = life fade, z/w reserved
  };

  static_assert(sizeof(Effects3dParticleGpu) == 64);

  struct Effects3dParticlePush {
    GpuAddress particles = 0;
    GpuAddress frame = 0;
  };

  static_assert(sizeof(Effects3dParticlePush) == 16);

  struct Effects3dRibbonPush {
    GpuAddress vertices = 0;
    GpuAddress frame = 0;
  };

  static_assert(sizeof(Effects3dRibbonPush) == 16);

  struct alignas(16) Effects3dRibbonGpu {
    glm::vec3 position { 0.f };
    float pad0 = 0.f;
    glm::vec4 color { 1.f };
    glm::vec2 uv { 0.f };
    glm::vec2 pad1 { 0.f };
  };

  static_assert(sizeof(Effects3dRibbonGpu) == 48);
  static_assert(sizeof(Ribbon3dVertex) == sizeof(Effects3dRibbonGpu));
} // namespace

void Particle3dQueue::emit(const Particle3d& particle) {
  if (particle.lifetime <= 0.f) {
    return;
  }
  this->particles.push_back(particle);
}

void Particle3dQueue::burst(const Particle3dBurstDesc& desc) {
  const uint32_t count = desc.count;
  for (uint32_t i = 0; i < count; ++i) {
    const float speed =
      std::max(glm::mix(desc.speed_min, desc.speed_max, random_unit(this->random_state)), 0.f);
    const float lifetime = std::max(
      glm::mix(desc.lifetime_min, desc.lifetime_max, random_unit(this->random_state)),
      0.001f
    );
    Particle3d particle;
    particle.position = desc.position;
    particle.velocity =
      random_spread_direction(this->random_state, desc.direction, desc.spread_rad) * speed;
    particle.size = std::max(desc.size, 0.f);
    particle.stretch = std::max(desc.stretch, 0.f);
    particle.color = desc.color;
    particle.lifetime = lifetime;
    particle.gravity = desc.gravity;
    particle.drag = std::max(desc.drag, 0.f);
    particle.shape = desc.shape;
    particle.additive = desc.additive;
    this->particles.push_back(particle);
  }
}

void Particle3dQueue::burst(glm::vec3 position, uint32_t count, const Particle3dBurstDesc& desc) {
  auto copy = desc;
  copy.position = position;
  copy.count = count;
  this->burst(copy);
}

void Particle3dQueue::burst(
  glm::vec3 position,
  uint32_t count,
  glm::vec4 color,
  float speed,
  float lifetime,
  float size,
  Particle3dShape shape,
  bool additive
) {
  Particle3dBurstDesc desc;
  desc.count = count;
  desc.position = position;
  desc.speed_min = speed;
  desc.speed_max = speed;
  desc.lifetime_min = lifetime;
  desc.lifetime_max = lifetime;
  desc.size = size;
  desc.color = color;
  desc.shape = shape;
  desc.additive = additive;
  this->burst(desc);
}

void Particle3dQueue::update(float delta_seconds) {
  const float delta = std::max(delta_seconds, 0.f);
  if (delta <= 0.f) {
    return;
  }
  for (auto& particle : this->particles) {
    particle.velocity += particle.gravity * delta;
    if (particle.drag > 0.f) {
      particle.velocity *= std::max(0.f, 1.f - particle.drag * delta);
    }
    particle.position += particle.velocity * delta;
    particle.age += delta;
  }
  std::erase_if(this->particles, [](const Particle3d& particle) {
    return particle.age >= particle.lifetime;
  });
}

void Particle3dQueue::clear() {
  this->particles.clear();
}

void Particle3dEmitter::burst(uint32_t count) {
  this->pending_burst += count;
}

void Ribbon3dQueue::push_ribbon(std::span<const Ribbon3dPoint> points, bool additive) {
  if (points.size() < 2) {
    return;
  }
  Ribbon3d ribbon;
  ribbon.points.assign(points.begin(), points.end());
  ribbon.additive = additive;
  this->ribbons.push_back(std::move(ribbon));
}

uint32_t
Ribbon3dQueue::push_ribbon(std::span<const Ribbon3dPoint> points, float lifetime, bool additive) {
  if (points.size() < 2) {
    return 0;
  }
  Ribbon3d ribbon;
  ribbon.points.assign(points.begin(), points.end());
  ribbon.additive = additive;
  ribbon.lifetime = std::max(lifetime, 0.f);
  ribbon.id = this->next_id_++;
  if (ribbon.id == 0) {
    ribbon.id = this->next_id_++;
  }
  this->ribbons.push_back(std::move(ribbon));
  return this->ribbons.back().id;
}

void Ribbon3dQueue::update(float delta_seconds) {
  const float delta = std::max(delta_seconds, 0.f);
  if (delta <= 0.f) {
    return;
  }
  for (auto& ribbon : this->ribbons) {
    if (ribbon.lifetime > 0.f) {
      ribbon.age += delta;
    }
  }
  std::erase_if(this->ribbons, [](const Ribbon3d& ribbon) {
    return ribbon.lifetime > 0.f && ribbon.age >= ribbon.lifetime;
  });
}

void Ribbon3dQueue::clear() {
  this->ribbons.clear();
}

void Ribbon3dQueue::clear_transient() {
  std::erase_if(this->ribbons, [](const Ribbon3d& ribbon) { return ribbon.lifetime <= 0.f; });
}

void Ribbon3dQueue::build_all(
  glm::vec3 camera_position,
  bool additive,
  std::vector<Ribbon3dVertex>& out
) const {
  for (const auto& ribbon : this->ribbons) {
    if (ribbon.additive != additive) {
      continue;
    }
    const float fade = ribbon.lifetime > 0.f
      ? glm::clamp(1.f - ribbon.age / std::max(ribbon.lifetime, 1e-5f), 0.f, 1.f)
      : 1.f;
    append_vertices(ribbon.points, camera_position, fade, out);
  }
}

void Ribbon3dQueue::build_vertices(
  std::span<const Ribbon3dPoint> points,
  glm::vec3 camera_position,
  std::vector<Ribbon3dVertex>& out
) {
  out.clear();
  append_vertices(points, camera_position, 1.f, out);
}

void Ribbon3dQueue::append_vertices(
  std::span<const Ribbon3dPoint> points,
  glm::vec3 camera_position,
  float fade,
  std::vector<Ribbon3dVertex>& out
) {
  const size_t count = points.size();
  if (count < 2) {
    return;
  }

  std::vector<Ribbon3dVertex> strip(count * 2);
  for (size_t i = 0; i < count; ++i) {
    const glm::vec3 previous = points[i > 0 ? i - 1 : i].position;
    const glm::vec3 next = points[i + 1 < count ? i + 1 : i].position;
    glm::vec3 tangent = next - previous;
    if (glm::length(tangent) < 1e-6f) {
      tangent = next - points[i].position;
    }
    if (glm::length(tangent) < 1e-6f) {
      tangent = points[i].position - previous;
    }
    if (glm::length(tangent) < 1e-6f) {
      tangent = glm::vec3(1.f, 0.f, 0.f);
    }
    tangent = glm::normalize(tangent);

    glm::vec3 view = camera_position - points[i].position;
    if (glm::length(view) < 1e-6f) {
      view = glm::vec3(0.f, 0.f, 1.f);
    }
    view = glm::normalize(view);
    glm::vec3 side = glm::cross(tangent, view);
    if (glm::length(side) < 1e-6f) {
      side = glm::cross(tangent, glm::vec3(0.f, 1.f, 0.f));
    }
    if (glm::length(side) < 1e-6f) {
      side = glm::cross(tangent, glm::vec3(0.f, 0.f, 1.f));
    }
    if (glm::length(side) < 1e-6f) {
      side = glm::vec3(1.f, 0.f, 0.f);
    }
    side = glm::normalize(side);

    const float u = float(i) / float(count - 1);
    const float half_width = std::max(points[i].width, 0.f) * 0.5f;
    glm::vec4 color = points[i].color;
    color.a *= glm::clamp(fade, 0.f, 1.f);
    Ribbon3dVertex left;
    left.position = points[i].position - side * half_width;
    left.color = color;
    left.uv = glm::vec2(u, 0.f);
    Ribbon3dVertex right;
    right.position = points[i].position + side * half_width;
    right.color = color;
    right.uv = glm::vec2(u, 1.f);
    strip[i * 2] = left;
    strip[i * 2 + 1] = right;
  }

  out.reserve(out.size() + (count - 1) * 6);
  for (size_t i = 0; i + 1 < count; ++i) {
    const size_t left = i * 2;
    const size_t right = left + 1;
    const size_t next_left = left + 2;
    const size_t next_right = left + 3;
    out.push_back(strip[left]);
    out.push_back(strip[right]);
    out.push_back(strip[next_left]);
    out.push_back(strip[right]);
    out.push_back(strip[next_right]);
    out.push_back(strip[next_left]);
  }
}

struct Effects3dPlugin::State {
  std::vector<Effects3dParticleGpu> additive_particles;
  std::vector<Effects3dParticleGpu> alpha_particles;
  std::vector<Ribbon3dVertex> additive_ribbons;
  std::vector<Ribbon3dVertex> alpha_ribbons;
};

Effects3dPlugin::Effects3dPlugin() : state_(std::make_unique<State>()) {}

Effects3dPlugin::~Effects3dPlugin() = default;

std::string_view Effects3dPlugin::name() const {
  return "effects_3d";
}

std::vector<PluginId> Effects3dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}


hierro::Status Effects3dPlugin::build(App& app) {
  app.world().register_required<Particle3dEmitter, Transform>();
  app.world().ensure_resource<Particle3dQueue>();
  app.world().ensure_resource<Ribbon3dQueue>();
  app.world().ensure_resource<Effects3dStats>();

  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Effects 3D", 230, false, [](World& w, DebugUi& ui) {
      const auto* stats = w.try_resource<Effects3dStats>();
      if (!stats) {
        return;
      }
      ui.text("Active particles: " + std::to_string(stats->active_particles));
      ui.text("Ribbon vertices: " + std::to_string(stats->ribbon_vertices));
      ui.text("Draw calls: " + std::to_string(stats->particle_draws + stats->ribbon_draws));
    });
  });

  app.add_system(Stage::Update, [](World& world) {
    const auto* time = world.try_resource<Time>();
    const float delta = time ? std::max(time->delta_seconds, 0.f) : 0.f;
    auto& particles = world.ensure_resource<Particle3dQueue>();
    auto& ribbons = world.ensure_resource<Ribbon3dQueue>();
    particles.update(delta);
    ribbons.update(delta);

    auto& registry = world.registry();
    for (auto [entity, emitter] : registry.view<Particle3dEmitter>().each()) {
      if (!emitter.active) {
        emitter.pending_burst = 0;
        continue;
      }
      if (emitter.pending_burst == 0u && emitter.emit_rate <= 0.f) {
        continue;
      }
      auto* runtime = registry.try_get<Particle3dEmitterRuntime>(entity);
      if (!runtime) {
        runtime = &registry.emplace<Particle3dEmitterRuntime>(entity);
      }
      uint32_t spawn_count = emitter.pending_burst;
      emitter.pending_burst = 0;
      if (emitter.active && emitter.emit_rate > 0.f && delta > 0.f) {
        runtime->spawn_accumulator += emitter.emit_rate * delta;
        const auto continuous = static_cast<uint32_t>(runtime->spawn_accumulator);
        runtime->spawn_accumulator -= float(continuous);
        spawn_count += continuous;
      }
      spawn_count = std::min(spawn_count, emitter.max_particles);
      if (spawn_count == 0u) {
        continue;
      }
      glm::vec3 position { 0.f };
      if (
        const auto* world_transform = registry.try_get<GlobalTransform>(entity); world_transform
      ) {
        position = glm::vec3(world_transform->matrix[3]);
      } else if (const auto* transform = registry.try_get<Transform>(entity); transform) {
        position = transform->position;
      } else {
        continue;
      }
      Particle3dBurstDesc desc;
      desc.count = spawn_count;
      desc.position = position;
      desc.direction = emitter.direction;
      desc.spread_rad = emitter.spread_rad;
      desc.speed_min = emitter.speed_min;
      desc.speed_max = emitter.speed_max;
      desc.lifetime_min = emitter.lifetime_min;
      desc.lifetime_max = emitter.lifetime_max;
      desc.size = emitter.size;
      desc.stretch = emitter.stretch;
      desc.color = emitter.color_start;
      desc.shape = emitter.shape;
      desc.gravity = emitter.gravity;
      desc.drag = emitter.drag;
      desc.additive = emitter.additive;
      particles.burst(desc);
    }
  });

  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto& state = *this->state_;
        state.additive_particles.clear();
        state.alpha_particles.clear();
        state.additive_ribbons.clear();
        state.alpha_ribbons.clear();
        auto& stats = world.ensure_resource<Effects3dStats>();
        stats = {};
        auto& particles = world.ensure_resource<Particle3dQueue>();
        auto& ribbons = world.ensure_resource<Ribbon3dQueue>();
        const auto* camera = world.try_resource<FrameCamera>();
        if (!camera || !camera->valid) {
          ribbons.clear_transient();
          if (auto* render = world.try_resource<RenderDevice>(); render) {
            const auto& targets = world.ensure_resource<SceneTargets>();
            if (auto* pass = render->graph().pass(targets.effects_3d_pass); pass) {
              pass->set_enabled(false);
            }
          }
          return hierro::Ok();
        }
        for (const auto& particle : particles.particles) {
          if (particle.age >= particle.lifetime) {
            continue;
          }
          const float life = particle.lifetime > 0.f ? particle.age / particle.lifetime : 1.f;
          const float fade = glm::clamp(1.f - life, 0.f, 1.f);
          if (fade <= 0.0001f) {
            continue;
          }
          Effects3dParticleGpu gpu;
          gpu.position_size = glm::vec4(particle.position, std::max(particle.size, 0.f));
          gpu.color = particle.color;
          gpu.color.a *= fade;
          gpu.velocity_stretch = glm::vec4(particle.velocity, std::max(particle.stretch, 0.f));
          gpu.params = glm::vec4(static_cast<float>(particle.shape), fade, life, 0.f);
          (particle.additive ? state.additive_particles : state.alpha_particles).push_back(gpu);
        }
        std::stable_sort(
          state.alpha_particles.begin(),
          state.alpha_particles.end(),
          [&camera](const Effects3dParticleGpu& a, const Effects3dParticleGpu& b) {
            const glm::vec3 da = glm::vec3(a.position_size) - camera->camera_pos;
            const glm::vec3 db = glm::vec3(b.position_size) - camera->camera_pos;
            return glm::dot(da, da) > glm::dot(db, db);
          }
        );
        ribbons.build_all(camera->camera_pos, false, state.alpha_ribbons);
        ribbons.build_all(camera->camera_pos, true, state.additive_ribbons);
        ribbons.clear_transient();

        stats.active_particles = static_cast<uint32_t>(particles.active_count());
        stats.ribbon_vertices =
          static_cast<uint32_t>(state.alpha_ribbons.size() + state.additive_ribbons.size());
        stats.particle_draws =
          (state.alpha_particles.empty() ? 0u : 1u) + (state.additive_particles.empty() ? 0u : 1u);
        stats.ribbon_draws =
          (state.alpha_ribbons.empty() ? 0u : 1u) + (state.additive_ribbons.empty() ? 0u : 1u);
        if (auto* render = world.try_resource<RenderDevice>(); render) {
          const auto& targets = world.ensure_resource<SceneTargets>();
          if (auto* pass = render->graph().pass(targets.effects_3d_pass); pass) {
            pass->set_enabled(
              !state.alpha_particles.empty() || !state.additive_particles.empty()
              || !state.alpha_ribbons.empty() || !state.additive_ribbons.empty()
            );
          }
        }
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<SceneTargets>();
    const auto color_target = targets.hdr_color;
    if (color_target == ImageId{}) {
      graph.add_diagnostic("effects_3d skipped: missing scene color target");
      return hierro::Ok();
    }
    const auto depth_target = targets.main_depth;
    const auto msaa_target = targets.msaa_color;
    const ImageId color_attachment =
      msaa_target != ImageId{} ? msaa_target : color_target;
    const ImageId resolve_target =
      msaa_target != ImageId{} ? color_target : ImageId{};
    const SampleCount samples =
      msaa_target != ImageId{} ? graph.image_samples(msaa_target) : SampleCount::e1;

    auto& pass = graph.add_pass("effects_3d");
    pass.set_phase(render_phases::kTransparent);
    targets.effects_3d_pass = pass.id();
    pass.write_color(ColorAttachment { color_attachment, LoadOp::eLoad, {}, resolve_target });
    if (depth_target != ImageId{}) {
      pass.write_depth(DepthAttachment { depth_target, LoadOp::eLoad, 1.f, 0 });
    }
    const GraphicsPipelineState base_state {
      .cull_mode = CullMode::eNone,
      .depth_compare = CompareOp::eLessOrEqual,
      .depth_test = depth_target != ImageId{},
      .depth_write = false,
      .blend = BlendMode::eAlpha,
      .samples = samples,
      .fragment_entry = "fragMain",
    };
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/hierro_scene_particle3d.spv", base_state));
    Pipeline* particle_alpha = pass.pipeline;
    HIERRO_ASSIGN_OR_RETURN(
      auto* particle_additive,
      pass.create_pipeline(
        "shaders/hierro_scene_particle3d.spv",
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_compare = CompareOp::eLessOrEqual,
          .depth_test = depth_target != ImageId{},
          .depth_write = false,
          .blend = BlendMode::eAdditive,
          .samples = samples,
          .fragment_entry = "fragMain",
        }
      )
    );
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/hierro_scene_ribbon3d.spv", base_state));
    Pipeline* ribbon_alpha = pass.pipeline;
    HIERRO_ASSIGN_OR_RETURN(
      auto* ribbon_additive,
      pass.create_pipeline(
        "shaders/hierro_scene_ribbon3d.spv",
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_compare = CompareOp::eLessOrEqual,
          .depth_test = depth_target != ImageId{},
          .depth_write = false,
          .blend = BlendMode::eAdditive,
          .samples = samples,
          .fragment_entry = "fragMain",
        }
      )
    );

    auto* world_ptr = &world;
    auto* state_ptr = this->state_.get();
    pass.on_execute(
      [world_ptr, state_ptr, particle_alpha, particle_additive, ribbon_alpha, ribbon_additive](
        RenderContext& ctx
      ) -> hierro::Status {
        auto& state = *state_ptr;
        const auto& camera = world_ptr->resource<FrameCamera>();
        if (!camera.valid) {
          return hierro::Ok();
        }
        const auto extent = ctx.extent();
        Effects3dFrameUbo frame;
        frame.view_proj = camera.proj * camera.view;
        const glm::vec3 camera_right = glm::normalize(glm::vec3(camera.camera_world[0]));
        const glm::vec3 camera_up = glm::normalize(glm::vec3(camera.camera_world[1]));
        frame.camera_right = glm::vec4(camera_right, 0.f);
        frame.camera_up = glm::vec4(camera_up, 0.f);
        frame.camera_pos = glm::vec4(camera.camera_pos, 1.f);
        frame.viewport = glm::vec4(
          float(std::max(extent.width, 1u)),
          float(std::max(extent.height, 1u)),
          0.f,
          0.f
        );
        HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));

        const auto draw_particles = [&](
                                      const std::vector<Effects3dParticleGpu>& particles,
                                      Pipeline* pipeline
                                    ) -> hierro::Status {
          if (particles.empty() || !pipeline) {
            return hierro::Ok();
          }
          HIERRO_ASSIGN_OR_RETURN(
            auto particle_address,
            ctx.upload_transient(
              particles.data(),
              particles.size() * sizeof(Effects3dParticleGpu),
              16
            )
          );
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
          ctx.push_data(Effects3dParticlePush { particle_address, frame_address });
          ctx.draw(6, static_cast<uint32_t>(particles.size()));
          return hierro::Ok();
        };
        const auto draw_ribbons =
          [&](const std::vector<Ribbon3dVertex>& ribbons, Pipeline* pipeline) -> hierro::Status {
          if (ribbons.empty() || !pipeline) {
            return hierro::Ok();
          }
          HIERRO_ASSIGN_OR_RETURN(
            auto ribbon_address,
            ctx.upload_transient(ribbons.data(), ribbons.size() * sizeof(Ribbon3dVertex), 16)
          );
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
          ctx.push_data(Effects3dRibbonPush { ribbon_address, frame_address });
          ctx.draw(static_cast<uint32_t>(ribbons.size()));
          return hierro::Ok();
        };

        HIERRO_RETURN_IF_ERROR(draw_ribbons(state.alpha_ribbons, ribbon_alpha));
        HIERRO_RETURN_IF_ERROR(draw_particles(state.alpha_particles, particle_alpha));
        HIERRO_RETURN_IF_ERROR(draw_ribbons(state.additive_ribbons, ribbon_additive));
        HIERRO_RETURN_IF_ERROR(draw_particles(state.additive_particles, particle_additive));
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  }).in_set<render_startup_sets::Effects>();
  return hierro::Ok();
}

} // namespace hierro
