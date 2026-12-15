#include "hierro/scene2d/sprite_2d_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/transform_plugin.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture_asset.hpp"
#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#include "hierro/scene2d/render_targets_2d.hpp"

namespace hierro {
namespace detail {
  void hierro_embedded_shaders_hierro_scene2d();
}

namespace {
  struct alignas(16) Sprite2dFrameUbo {
    glm::mat4 view_proj { 1.f };
    glm::vec4 viewport_time { 0.f };
  };

  static_assert(sizeof(Sprite2dFrameUbo) == 80);

  struct Sprite2dPush {
    GpuAddress instances = 0;
    GpuAddress frame = 0;
  };

  static_assert(sizeof(Sprite2dPush) == 16);

  struct SpriteBatch {
    BlendMode blend = BlendMode::eAlpha;
    uint32_t first_instance = 0;
    uint32_t count = 0;
  };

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

  void decompose_2d(
    const GlobalTransform& transform,
    glm::vec2& position,
    float& rotation,
    glm::vec2& scale
  ) {
    const glm::mat4& world = transform.matrix;
    position = glm::vec2(world[3]);
    rotation = glm::atan(world[0][1], world[0][0]);
    scale = glm::vec2(glm::length(glm::vec2(world[0])), glm::length(glm::vec2(world[1])));
  }

  Sprite2dSubmission make_submission(
    World& world,
    ResourceManager& resources,
    const GlobalTransform& transform,
    const Sprite& sprite
  ) {
    Sprite2dSubmission submission;
    auto& instance = submission.instance;
    glm::vec2 position;
    glm::vec2 scale;
    float rotation = 0.f;
    decompose_2d(transform, position, rotation, scale);
    scale = glm::abs(scale);
    instance.pos_size = glm::vec4(
      position.x,
      position.y,
      std::max(0.f, sprite.size.x * scale.x),
      std::max(0.f, sprite.size.y * scale.y)
    );
    instance.uv_rect = sprite.uv_rect;
    if (sprite.flip_x) {
      std::swap(instance.uv_rect.x, instance.uv_rect.z);
    }
    if (sprite.flip_y) {
      std::swap(instance.uv_rect.y, instance.uv_rect.w);
    }
    instance.color = sprite.color;
    instance.params =
      glm::vec4(rotation, sprite.anchor.x, sprite.anchor.y, sprite.soft_circle ? 1.f : 0.f);
    const auto texture = resolve_texture(resources, resolve_texture_handle(world, sprite.texture));
    instance.tex_index = texture.image;
    instance.samp_index = texture.sampler;
    submission.blend = sprite.blend;
    submission.z_order = sprite.z_order;
    submission.particle = false;
    return submission;
  }

  Sprite2dSubmission make_shape_submission(const GlobalTransform& transform, const Shape2d& shape) {
    Sprite2dSubmission submission;
    auto& instance = submission.instance;
    glm::vec2 position;
    glm::vec2 scale;
    float rotation = 0.f;
    decompose_2d(transform, position, rotation, scale);
    scale = glm::abs(scale);
    instance.pos_size = glm::vec4(
      position.x,
      position.y,
      std::max(0.f, shape.size.x * scale.x),
      std::max(0.f, shape.size.y * scale.y)
    );
    instance.uv_rect = glm::vec4(0.f, 0.f, 1.f, 1.f);
    instance.color = shape.fill_color;
    instance.params = glm::vec4(rotation, 0.5f, 0.5f, 0.f);
    instance.stroke_color = shape.stroke_color;
    instance.shape_params =
      glm::vec4(shape.corner_radius, shape.stroke_width, shape.param0, shape.param1);
    float inner_ratio = shape.param1;
    if (shape.kind == Shape2dKind::Arc) {
      const float radius = std::max(shape.size.x * 0.5f, 0.0001f);
      inner_ratio = std::clamp(1.f - shape.stroke_width / radius, 0.f, 0.999f);
    }
    instance.shape_params2 = glm::vec4(shape.feather, inner_ratio, 0.f, 0.f);
    instance.shape_kind = static_cast<uint32_t>(shape.kind) + 1u;
    submission.blend = shape.blend;
    submission.z_order = shape.z_order;
    submission.particle = false;
    return submission;
  }

  Sprite2dSubmission make_shape_submission(const Transform& transform, const Shape2d& shape) {
    Sprite2dSubmission submission;
    auto& instance = submission.instance;
    const glm::vec2 scale = glm::abs(glm::vec2(transform.scale));
    const glm::vec2 position = transform.xy();
    const float rotation = transform.rotation_z();
    instance.pos_size = glm::vec4(
      position.x,
      position.y,
      std::max(0.f, shape.size.x * scale.x),
      std::max(0.f, shape.size.y * scale.y)
    );
    instance.uv_rect = glm::vec4(0.f, 0.f, 1.f, 1.f);
    instance.color = shape.fill_color;
    instance.params = glm::vec4(rotation, 0.5f, 0.5f, 0.f);
    instance.stroke_color = shape.stroke_color;
    instance.shape_params =
      glm::vec4(shape.corner_radius, shape.stroke_width, shape.param0, shape.param1);
    float inner_ratio = shape.param1;
    if (shape.kind == Shape2dKind::Arc) {
      const float radius = std::max(shape.size.x * 0.5f, 0.0001f);
      inner_ratio = std::clamp(1.f - shape.stroke_width / radius, 0.f, 0.999f);
    }
    instance.shape_params2 = glm::vec4(shape.feather, inner_ratio, 0.f, 0.f);
    instance.shape_kind = static_cast<uint32_t>(shape.kind) + 1u;
    submission.blend = shape.blend;
    submission.z_order = shape.z_order;
    submission.particle = false;
    return submission;
  }

  bool active_camera(World& world, Camera2d& camera, GlobalTransform& transform) {
    auto view = world.registry().view<const Camera2d, const GlobalTransform>();
    for (const auto entity : view) {
      const auto& candidate = view.get<Camera2d>(entity);
      if (candidate.active) {
        camera = candidate;
        transform = view.get<GlobalTransform>(entity);
        return true;
      }
    }
    return false;
  }

  bool entity_visible(const entt::registry& registry, entt::entity entity) {
    const auto* inherited = registry.try_get<InheritedVisibility>(entity);
    if (inherited) {
      return inherited->visible;
    }
    const auto* visibility = registry.try_get<Visibility>(entity);
    return !visibility || *visibility != Visibility::Hidden;
  }
} // namespace

struct Sprite2dPlugin::State {
  std::vector<Sprite2dSubmission> sprites;
  std::vector<SpriteInstanceGpu> instances;
  std::vector<SpriteBatch> batches;
  glm::mat4 view_proj { 1.f };
  glm::vec2 viewport { 800.f, 600.f };
  bool has_camera = false;
};

Sprite2dPlugin::Sprite2dPlugin(Sprite2dConfig config) :
  config_(std::move(config)),
  state_(std::make_unique<State>()) {
  detail::hierro_embedded_shaders_hierro_scene2d();
}

Sprite2dPlugin::~Sprite2dPlugin() = default;

std::string_view Sprite2dPlugin::name() const {
  return "sprite_2d";
}

std::vector<PluginId> Sprite2dPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<TransformPlugin>() };
}

hierro::Status Sprite2dPlugin::build(App& app) {
  app.world().register_required<Sprite2d, Transform>();
  app.world().register_required<Shape2d, Transform>();
  app.world().register_required<Camera2d, Transform>();

  app.world().ensure_resource<Scene2dTargets>();
  app.world().ensure_resource<SpriteBatchStats>();
  app.world().ensure_resource<Sprite2dParticleQueue>();
  app.world().ensure_resource<Shape2dQueue>();
  app.world().ensure_resource<Sprite2dRenderTarget>();
  app.world().ensure_resource<Scene2dBackgroundLayer>();
  app.add_system(Stage::First, [](World& world) { world.ensure_resource<Shape2dQueue>().clear(); });
  app.add_system(Stage::Startup, [](World& world) {
    register_debug_panel_if_present(world, "Scene 2D", 210, false, [](World& w, DebugUi& ui) {
      const auto* stats = w.try_resource<SpriteBatchStats>();
      if (!stats) {
        return;
      }
      ui.text("Sprites: " + std::to_string(stats->sprite_count));
      ui.text("Particles: " + std::to_string(stats->particle_count));
      ui.text(
        "Batches: " + std::to_string(stats->batch_count)
        + "  Draw calls: " + std::to_string(stats->draw_calls)
      );
    });
  });
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto& state = *this->state_;
        auto& registry = world.registry();
        auto& queue = world.ensure_resource<Sprite2dParticleQueue>();
        queue.submissions.clear();
        state.sprites.clear();
        state.has_camera = false;
        Camera2d camera;
        GlobalTransform camera_transform;
        if (!active_camera(world, camera, camera_transform)) {
          state.sprites.clear();
          return hierro::Ok();
        }
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        const auto extent = render->get_renderer().get_extent();
        state.viewport =
          glm::vec2(float(std::max(extent.width, 1u)), float(std::max(extent.height, 1u)));
        state.view_proj = view_proj_2d(camera, camera_transform, extent);
        state.has_camera = true;
        const auto& targets = world.ensure_resource<Scene2dTargets>();
        if (auto* pass = render->graph().pass(targets.sprite_pass); pass) {
          pass->clear_color(
            camera.clear_color.r,
            camera.clear_color.g,
            camera.clear_color.b,
            camera.clear_color.a
          );
          const bool background = world.try_resource<Scene2dBackgroundLayer>()
            && world.resource<Scene2dBackgroundLayer>().present;
          pass->set_preserve(background || !camera.clear);
        }
        for (auto [entity, transform, sprite] : registry.view<GlobalTransform, Sprite>().each()) {
          if (!sprite.visible || !entity_visible(registry, entity)) {
            continue;
          }
          state.sprites.push_back(make_submission(world, render->resources(), transform, sprite));
        }
        for (auto [entity, transform, shape] : registry.view<GlobalTransform, Shape2d>().each()) {
          if (shape.visible && entity_visible(registry, entity)) {
            state.sprites.push_back(make_shape_submission(transform, shape));
          }
        }
        auto& shape_queue = world.ensure_resource<Shape2dQueue>();
        for (const auto& item : shape_queue.items) {
          if (item.shape.visible) {
            state.sprites.push_back(make_shape_submission(item.transform, item.shape));
          }
        }
        shape_queue.clear();
        return hierro::Ok();
      }
    )
    .in_set<Sprite2dCollectSet>();
  app
    .add_system(
      Stage::RenderExtract,
      [this](World& world) -> hierro::Status {
        auto& state = *this->state_;
        auto& queue = world.ensure_resource<Sprite2dParticleQueue>();
        std::vector<Sprite2dSubmission> all = std::move(state.sprites);
        all.insert(
          all.end(),
          std::make_move_iterator(queue.submissions.begin()),
          std::make_move_iterator(queue.submissions.end())
        );
        queue.submissions.clear();
        std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
          return a.z_order < b.z_order;
        });

        state.instances.clear();
        state.batches.clear();
        state.instances.reserve(all.size());
        const auto* stats = world.try_resource<SpriteBatchStats>();
        (void)stats;
        auto& mutable_stats = world.resource<SpriteBatchStats>();
        mutable_stats.sprite_count = 0;
        mutable_stats.particle_count = 0;
        mutable_stats.batch_count = 0;
        mutable_stats.draw_calls = 0;
        for (const auto& submission : all) {
          if (submission.blend == BlendMode::eAdditive) {
            ++mutable_stats.particle_count;
          } else {
            ++mutable_stats.sprite_count;
          }
          if (state.batches.empty() || state.batches.back().blend != submission.blend) {
            state.batches.push_back(
              SpriteBatch { submission.blend, static_cast<uint32_t>(state.instances.size()), 0u }
            );
          }
          state.batches.back().count++;
          state.instances.push_back(submission.instance);
        }
        mutable_stats.batch_count = static_cast<uint32_t>(state.batches.size());
        mutable_stats.draw_calls = mutable_stats.batch_count;
        return hierro::Ok();
      }
    )
    .in_set<Sprite2dFinalizeSet>()
    .after<Sprite2dCollectSet>()
    .after<Particle2dExtractSet>();

  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    auto& targets = world.ensure_resource<Scene2dTargets>();
    ImageId render_target = this->config_.target;
    if (this->config_.hdr_target) {
      render_target = graph.add_color_target(Format::eR16G16B16A16F);
      graph.set_debug_name(render_target, "scene2d.hdr");
    }
    targets.hdr_color = render_target;
    targets.final_color = render_target;
    targets.hdr_writers.clear();
    world.ensure_resource<Sprite2dRenderTarget>().target = render_target;
    auto& pass = graph.add_pass("sprite_2d");
    targets.sprite_pass = pass.id();
    targets.hdr_writers.push_back(pass.id());
    auto& outputs = world.ensure_resource<RenderOutputs>();
    outputs.scene_color = render_target;
    if (render_target == ImageId::swapchain()) {
      pass.write_swapchain();
    } else {
      pass.write(render_target);
    }
    pass.clear_color(
      this->config_.clear_color.r,
      this->config_.clear_color.g,
      this->config_.clear_color.b,
      this->config_.clear_color.a
    );
    const GraphicsPipelineState alpha_state {
      .cull_mode = CullMode::eNone,
      .depth_test = false,
      .depth_write = false,
      .blend = BlendMode::eAlpha,
    };
    HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(this->config_.shader_path, alpha_state));
    Pipeline* alpha_pipeline = pass.pipeline;
    HIERRO_ASSIGN_OR_RETURN(
      auto* additive_pipeline,
      pass.create_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_test = false,
          .depth_write = false,
          .blend = BlendMode::eAdditive,
        }
      )
    );
    auto* world_ptr = &world;
    pass.on_execute(
      [this, world_ptr, alpha_pipeline, additive_pipeline](RenderContext& ctx) -> hierro::Status {
        auto& state = *this->state_;
        if (!state.has_camera || state.instances.empty() || state.batches.empty()) {
          return hierro::Ok();
        }
        const auto extent = ctx.extent();
        Sprite2dFrameUbo frame;
        frame.view_proj = state.view_proj;
        frame.viewport_time = glm::vec4(
          float(std::max(extent.width, 1u)),
          float(std::max(extent.height, 1u)),
          world_ptr->try_resource<Time>() ? world_ptr->resource<Time>().elapsed_seconds : 0.f,
          0.f
        );
        HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
        HIERRO_ASSIGN_OR_RETURN(
          auto instances_address,
          ctx.upload_transient(
            state.instances.data(),
            state.instances.size() * sizeof(SpriteInstanceGpu),
            16
          )
        );
        for (const auto& batch : state.batches) {
          if (batch.count == 0) {
            continue;
          }
          HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(
            batch.blend == BlendMode::eAdditive ? additive_pipeline : alpha_pipeline
          ));
          const GpuAddress batch_instances = instances_address
            + static_cast<GpuAddress>(batch.first_instance) * sizeof(SpriteInstanceGpu);
          ctx.push_data(Sprite2dPush { batch_instances, frame_address });
          ctx.draw(6, batch.count, 0, 0);
        }
        return hierro::Ok();
      }
    );
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
