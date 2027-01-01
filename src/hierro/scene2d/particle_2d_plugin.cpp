#include "hierro/scene2d/particle_2d_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace hierro {
namespace {
  float random_unit(uint32_t& state) {
    state = state * 1664525u + 1013904223u;
    return float(state >> 8u) / 16777216.f;
  }

  glm::vec2 random_direction(uint32_t& state, const ParticleEmitter2d& emitter) {
    const float jitter = (random_unit(state) * 2.f - 1.f) * emitter.spread_rad * 0.5f;
    const float angle = emitter.direction_rad + jitter;
    return glm::vec2(std::cos(angle), std::sin(angle));
  }

  void spawn_particles(
    const Transform& transform,
    const ParticleEmitter2d& emitter,
    Particle2dRuntime& runtime,
    uint32_t count
  ) {
    const uint32_t room = emitter.max_particles > runtime.particles.size()
      ? emitter.max_particles - static_cast<uint32_t>(runtime.particles.size())
      : 0u;
    count = std::min(count, room);
    for (uint32_t i = 0; i < count; ++i) {
      const float speed =
        glm::mix(emitter.speed_min, emitter.speed_max, random_unit(runtime.random_state));
      const float lifetime =
        glm::mix(emitter.lifetime_min, emitter.lifetime_max, random_unit(runtime.random_state));
      Particle2d particle;
      particle.position = transform.xy();
      particle.velocity = random_direction(runtime.random_state, emitter) * speed;
      particle.lifetime = std::max(lifetime, 0.001f);
      runtime.particles.push_back(particle);
    }
  }

  bool entity_visible(const entt::registry& registry, entt::entity entity) {
    const auto* inherited = registry.try_get<InheritedVisibility>(entity);
    if (inherited) {
      return inherited->visible;
    }
    const auto* visibility = registry.try_get<Visibility>(entity);
    return !visibility || *visibility != Visibility::Hidden;
  }

  SampledImage resolve_texture(ResourceManager& resources, TextureHandle handle) {
    if (!handle.valid()) {
      return {};
    }
    auto* texture = resources.get(handle);
    if (!texture) {
      return {};
    }
    auto handles = texture->handles();
    return handles ? SampledImage { handles->texture, handles->sampler } : SampledImage {};
  }
} // namespace

void ParticleEmitter2d::burst(uint32_t count) {
  this->pending_burst += count;
}

std::string_view Particle2dPlugin::name() const {
  return "particle_2d";
}

std::vector<PluginId> Particle2dPlugin::requires_plugins() const {
  return { plugin_id<Sprite2dPlugin>() };
}

hierro::Status Particle2dPlugin::build(App& app) {
  app.world().register_required<ParticleEmitter2d, Transform>();
  app.add_system(Stage::Update, [](World& world) {
    const auto* time = world.try_resource<Time>();
    const float delta = time ? std::max(time->delta_seconds, 0.f) : 0.f;
    auto& registry = world.registry();
    for (auto [entity, transform, emitter] : registry.view<Transform, ParticleEmitter2d>().each()) {
      auto* runtime = registry.try_get<Particle2dRuntime>(entity);
      if (!runtime) {
        runtime = &registry.emplace<Particle2dRuntime>(entity);
        runtime->random_state ^= static_cast<uint32_t>(entt::to_integral(entity));
      }
      if (emitter.active && delta > 0.f) {
        runtime->spawn_accumulator += emitter.emit_rate * delta;
        uint32_t spawn_count = static_cast<uint32_t>(runtime->spawn_accumulator);
        runtime->spawn_accumulator -= float(spawn_count);
        spawn_count += emitter.pending_burst;
        spawn_particles(transform, emitter, *runtime, spawn_count);
      }
      emitter.pending_burst = 0;

      for (auto& particle : runtime->particles) {
        particle.velocity += emitter.gravity * delta;
        if (emitter.damping > 0.f) {
          particle.velocity *= std::max(0.f, 1.f - emitter.damping * delta);
        }
        particle.position += particle.velocity * delta;
        particle.age += delta;
      }
      std::erase_if(runtime->particles, [](const Particle2d& particle) {
        return particle.age >= particle.lifetime;
      });
    }
  });

  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        auto& queue = world.ensure_resource<Sprite2dParticleQueue>();
        auto& registry = world.registry();
        for (auto [entity, transform, emitter] :
             registry.view<Transform, ParticleEmitter2d>().each()) {
          (void)entity;
          const auto* runtime = registry.try_get<Particle2dRuntime>(entity);
          if (!runtime || !entity_visible(registry, entity)) {
            continue;
          }
          const auto texture =
            resolve_texture(render->resources(), resolve_texture_handle(world, emitter.texture));
          for (const auto& particle : runtime->particles) {
            const float t = std::clamp(
              particle.lifetime > 0.f ? particle.age / particle.lifetime : 1.f,
              0.f,
              1.f
            );
            Sprite2dSubmission submission;
            const float size = glm::mix(emitter.start_size, emitter.end_size, t);
            submission.instance.pos_size = glm::vec4(
              particle.position.x,
              particle.position.y,
              std::max(0.f, size),
              std::max(0.f, size)
            );
            submission.instance.color = glm::mix(emitter.start_color, emitter.end_color, t);
            submission.instance.params =
              glm::vec4(0.f, 0.5f, 0.5f, texture.image == UINT32_MAX ? 1.f : 0.f);
            submission.instance.tex_index = texture.image;
            submission.instance.samp_index = texture.sampler;
            submission.blend = emitter.blend;
            submission.z_order = emitter.z_order;
            submission.particle = true;
            queue.submissions.push_back(submission);
          }
        }
        return hierro::Ok();
      }
    )
    .in_set<Particle2dExtractSet>()
    .after<Sprite2dCollectSet>();
  return hierro::Ok();
}

} // namespace hierro
