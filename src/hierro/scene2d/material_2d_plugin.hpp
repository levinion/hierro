#pragma once

#include "hierro/core/ecs/app.hpp"
#include "hierro/core/asset/assets.hpp"
#include "hierro/core/asset/handle.hpp"
#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/spatial/transform_plugin.hpp"
#include "hierro/core/base/types.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/rhi/pipeline.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/scene2d/components_2d.hpp"
#include "hierro/scene2d/sprite_2d_plugin.hpp"
#include <algorithm>
#include <concepts>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <typeinfo>
#include <type_traits>
#include <utility>
#include "hierro/scene2d/render_targets_2d.hpp"

namespace hierro {

struct alignas(16) Material2dFrameUbo {
  glm::mat4 view_proj { 1.f };
  glm::vec4 viewport_time { 0.f };
};

static_assert(sizeof(Material2dFrameUbo) == 80);

enum class Material2dLayer : uint8_t {
  Background = 0,
  Foreground = 1,
};

struct Material2dPush {
  GpuAddress frame = 0;
  GpuAddress material = 0;
  glm::vec4 params { 0.f }; // xy=position, z=rotation, w=fullscreen
  glm::vec2 size { 0.f };
  glm::vec2 pad { 0.f };
};

static_assert(sizeof(Material2dPush) == 48);

template<typename M>
concept CustomMaterial2d = requires(const M& material, ResourceManager& resources) {
  typename M::UniformData;
  requires GpuTrivialData<typename M::UniformData>;
  requires std::is_default_constructible_v<M>;
  { material.shader_path() } -> std::convertible_to<std::filesystem::path>;
  { material.uniform_data(resources) } -> std::same_as<typename M::UniformData>;
};

inline bool entity_visible_2d(const entt::registry& registry, entt::entity entity) {
  const auto* inherited = registry.try_get<InheritedVisibility>(entity);
  if (inherited) {
    return inherited->visible;
  }
  const auto* visibility = registry.try_get<Visibility>(entity);
  return !visibility || *visibility != Visibility::Hidden;
}

template<typename M>
struct Quad2d {
  Handle<M> material {};
  glm::vec2 size { 0.f };
  float z_order = 0.f;
  bool fullscreen = false;
  bool visible = true;
};

template<CustomMaterial2d M>
class Material2dPlugin final: public Plugin {
public:
  explicit Material2dPlugin(
    ImageId target = ImageId::swapchain(),
    glm::vec4 clear_color = { 0.f, 0.f, 0.f, 1.f },
    Material2dLayer layer = Material2dLayer::Foreground
  ) :
    target_(target),
    clear_color_(clear_color),
    layer_(layer) {}

  std::string_view name() const override {
    return "material_2d";
  }

  std::vector<PluginId> requires_plugins() const override {
    return { plugin_id<RenderPlugin>(), plugin_id<TransformPlugin>() };
  }

  std::vector<PluginId> after_plugins() const override {
    return { plugin_id<Sprite2dPlugin>() };
  }

  hierro::Status build(App& app) override {
    app.world().register_required<Quad2d<M>, Transform>();
    app.world().ensure_resource<Assets<M>>();
    app.world().ensure_resource<Events<AssetEvent<M>>>();
    app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return hierro::Ok();
      }
      auto& graph = render->graph();
      M prototype {};
      BlendMode blend = BlendMode::eAlpha;
      if constexpr (requires { prototype.blend_mode(); }) {
        blend = prototype.blend_mode();
      }
      auto& targets = world.ensure_resource<Scene2dTargets>();
      ImageId pass_target = this->target_;
      if (targets.hdr_color != ImageId{}) {
        pass_target = targets.hdr_color;
      }
      auto* sprite_pass = graph.pass(targets.sprite_pass);
      bool shares_sprite_target = false;
      if (auto* sprite_target = world.try_resource<Sprite2dRenderTarget>(); sprite_target) {
        shares_sprite_target = sprite_target->target == pass_target;
      }
      auto& pass = graph.add_pass("material_2d_" + std::to_string(typeid(M).hash_code()));
      targets.hdr_writers.push_back(pass.id());
      LoadOp load_op = LoadOp::eLoad;
      if (this->layer_ == Material2dLayer::Background) {
        auto& background = world.ensure_resource<Scene2dBackgroundLayer>();
        background.present = background.present || shares_sprite_target;
        load_op = background.has_writer ? LoadOp::eLoad : LoadOp::eClear;
        background.has_writer = true;
        if (shares_sprite_target && sprite_pass) {
          sprite_pass->after(pass);
          if (pass_target == ImageId::swapchain()) {
            sprite_pass->write_color(ColorAttachment { ImageId::swapchain(), LoadOp::eLoad, {} });
          } else {
            sprite_pass->set_preserve(true);
          }
        }
      } else if (sprite_pass) {
        pass.after(*sprite_pass);
      }
      pass.write_color(
        ColorAttachment {
          pass_target,
          load_op,
          {
            this->clear_color_.r,
            this->clear_color_.g,
            this->clear_color_.b,
            this->clear_color_.a,
          },
        }
      );
      HIERRO_RETURN_IF_ERROR(pass.attach_pipeline(
        prototype.shader_path(),
        GraphicsPipelineState {
          .cull_mode = CullMode::eNone,
          .depth_test = false,
          .depth_write = false,
          .blend = blend,
        }
      ));

      auto* world_ptr = &world;
      pass.on_execute([world_ptr](RenderContext& ctx) -> hierro::Status {
        auto& registry = world_ptr->registry();
        Camera2d camera;
        GlobalTransform camera_transform;
        bool camera_found = false;
        auto camera_view = registry.view<const Camera2d, const GlobalTransform>();
        for (const auto entity : camera_view) {
          const auto& candidate = camera_view.get<Camera2d>(entity);
          if (candidate.active) {
            camera = candidate;
            camera_transform = camera_view.get<GlobalTransform>(entity);
            camera_found = true;
            break;
          }
        }
        if (!camera_found) {
          return hierro::Ok();
        }
        auto* material_assets = world_ptr->try_resource<Assets<M>>();
        auto* render = world_ptr->try_resource<RenderDevice>();
        if (!material_assets || !render) {
          return hierro::Ok();
        }
        const auto extent = ctx.extent();
        Material2dFrameUbo frame;
        frame.view_proj = view_proj_2d(camera, camera_transform, extent);
        frame.viewport_time = glm::vec4(
          float(std::max(extent.width, 1u)),
          float(std::max(extent.height, 1u)),
          world_ptr->try_resource<Time>() ? world_ptr->resource<Time>().elapsed_seconds : 0.f,
          0.f
        );
        HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));

        std::vector<entt::entity> entities;
        for (const auto entity : registry.view<const GlobalTransform, const Quad2d<M>>()) {
          const auto& quad = registry.get<Quad2d<M>>(entity);
          if (quad.visible && entity_visible_2d(registry, entity)) {
            entities.push_back(entity);
          }
        }
        std::stable_sort(entities.begin(), entities.end(), [&registry](auto a, auto b) {
          return registry.get<Quad2d<M>>(a).z_order < registry.get<Quad2d<M>>(b).z_order;
        });
        for (const auto entity : entities) {
          const auto& quad = registry.get<Quad2d<M>>(entity);
          const auto& transform = registry.get<GlobalTransform>(entity);
          const auto* material = material_assets->get(quad.material);
          if (!material) {
            continue;
          }
          const auto uniform = material->uniform_data(render->resources());
          HIERRO_ASSIGN_OR_RETURN(auto material_address, ctx.upload_transient(uniform));
          ctx.push_data(
            Material2dPush {
              frame_address,
              material_address,
              glm::vec4(
                transform.matrix[3][0],
                transform.matrix[3][1],
                glm::atan(transform.matrix[0][1], transform.matrix[0][0]),
                quad.fullscreen ? 1.f : 0.f
              ),
              quad.size,
              glm::vec2(0.f),
            }
          );
          ctx.draw(6);
        }
        return hierro::Ok();
      });
      return hierro::Ok();
    });
    return hierro::Ok();
  }

private:
  ImageId target_ = ImageId::swapchain();
  glm::vec4 clear_color_ { 0.f, 0.f, 0.f, 1.f };
  Material2dLayer layer_ = Material2dLayer::Foreground;
};

} // namespace hierro
