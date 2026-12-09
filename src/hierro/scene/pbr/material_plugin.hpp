#pragma once

#include "hierro/core/app.hpp"
#include "hierro/core/assets.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/world.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/pipeline.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/render_data.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

template<typename M>
struct MaterialMesh {
  Handle<MeshAsset> mesh {};
  Handle<M> material;
  bool visible = true;
};

template<typename M>
concept CustomMaterial = requires(const M& material, ResourceManager& resources) {
  typename M::UniformData;
  requires std::is_trivially_copyable_v<typename M::UniformData>;
  { material.shader_path() } -> std::convertible_to<std::filesystem::path>;
  { material.uniform_data(resources) } -> std::same_as<typename M::UniformData>;
};

struct alignas(16) CustomMaterialFrameUbo {
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::vec4 camera_pos { 0.f }; // xyz = position, w = elapsed seconds
};

struct alignas(16) CustomMaterialPush {
  glm::mat4 model { 1.f };
  uint64_t frame_address = 0;
  uint64_t material_address = 0;
};

// Internal ABI extension: the documented CustomMaterialPush prefix followed by
// vertex-pulling addresses for mesh-backed custom material draws.
struct alignas(16) CustomMaterialDrawPush {
  CustomMaterialPush material;
  GpuAddress vertices = 0;
  GpuAddress indices = 0;
};

static_assert(sizeof(CustomMaterialPush) == 80);
static_assert(sizeof(CustomMaterialDrawPush) == 96);

template<typename M>
struct MaterialDraw {
  glm::mat4 model { 1.f };
  MeshAddress mesh;
  uint32_t index_count = 0;
  uint32_t entity_id = 0;
  Handle<M> material;
  AlphaMode alpha_mode = AlphaMode::Opaque;
  float camera_distance = 0.f;
};

template<typename M>
struct ExtractedMaterialDraws {
  std::vector<MaterialDraw<M>> items;
};

struct UnlitMaterial {
  struct UniformData {
    glm::vec4 base_color { 1.f };
  };

  glm::vec4 color { 1.f };
  AlphaMode alpha = AlphaMode::Opaque;

  std::filesystem::path shader_path() const {
    return "shaders/hierro_scene_unlit.spv";
  }

  UniformData uniform_data(ResourceManager&) const {
    return UniformData { color };
  }

  AlphaMode alpha_mode() const {
    return this->alpha;
  }
};

namespace material_detail {
  template<typename M>
  AlphaMode alpha_mode(const M& material) {
    if constexpr (requires { material.alpha_mode(); }) {
      return static_cast<AlphaMode>(material.alpha_mode());
    }
    return AlphaMode::Opaque;
  }

  template<typename M>
  CullMode cull_mode(const M& material) {
    if constexpr (requires { material.cull_mode(); }) {
      return static_cast<CullMode>(material.cull_mode());
    }
    return CullMode::eBack;
  }

  template<typename M>
  bool depth_write(const M& material) {
    if constexpr (requires { material.depth_write(); }) {
      return static_cast<bool>(material.depth_write());
    }
    return alpha_mode(material) != AlphaMode::Blend;
  }

  inline bool entity_visible(entt::registry& registry, entt::entity entity) {
    std::unordered_set<entt::entity> visiting;
    auto current = entity;
    while (current != entt::null && registry.valid(current) && visiting.insert(current).second) {
      if (
        const auto* inherited = registry.try_get<InheritedVisibility>(current);
        inherited && !inherited->visible
      ) {
        return false;
      }
      if (const auto* visibility = registry.try_get<Visibility>(current); visibility) {
        if (*visibility == Visibility::Hidden) {
          return false;
        }
      }
      const auto* parent = registry.try_get<Parent>(current);
      current = parent ? parent->entity : entt::null;
    }
    return true;
  }
} // namespace material_detail

template<CustomMaterial M>
class MaterialPlugin final: public Plugin {
public:
  MaterialPlugin() : state_(std::make_shared<State>()) {}

  std::string_view name() const override {
    static const std::string value =
      "custom_material_" + std::to_string(entt::type_hash<M>::value());
    return value;
  }

  std::vector<PluginId> requires_plugins() const override {
    return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
  }

  std::vector<std::string_view> after_slots() const override {
    return { "main_renderer" };
  }

  hierro::Status build(App& app) override {
    app.world().ensure_resource<Assets<M>>();
    app.add_event<AssetEvent<M>>();
    app.world().ensure_resource<ExtractedMaterialDraws<M>>();

    app
      .add_system(
        Stage::RenderExtract,
        [](World& world) -> hierro::Status {
          auto* render = world.try_resource<RenderDevice>();
          auto* assets = world.try_resource<Assets<M>>();
          auto* camera = world.try_resource<FrameCamera>();
          auto* output = world.try_resource<ExtractedMaterialDraws<M>>();
          if (!render || !assets || !camera || !output) {
            return hierro::Ok();
          }
          output->items.clear();
          auto& registry = world.registry();
          auto& resources = render->resources();
          for (auto entity : registry.view<const GlobalTransform, const MaterialMesh<M>>()) {
            const auto& mesh = registry.get<MaterialMesh<M>>(entity);
            if (!mesh.visible || !material_detail::entity_visible(registry, entity)) {
              continue;
            }
            const auto* layers = registry.try_get<RenderLayers>(entity);
            const RenderLayers entity_layers = layers ? *layers : RenderLayers::layer(0);
            if (!entity_layers.intersects(camera->layers)) {
              continue;
            }
            const auto* material = assets->get(mesh.material);
            if (!material) {
              continue;
            }
            const auto mesh_handle = resolve_mesh_handle(world, mesh.mesh);
            auto address = resources.mesh_address(mesh_handle);
            if (!address) {
              continue;
            }
            const auto& world_transform = registry.get<GlobalTransform>(entity);
            MaterialDraw<M> draw;
            draw.model = world_transform.matrix;
            draw.mesh = *address;
            draw.index_count = draw.mesh.index_count;
            draw.entity_id = static_cast<uint32_t>(entt::to_integral(entity));
            draw.material = mesh.material;
            draw.alpha_mode = material_detail::alpha_mode(*material);
            draw.camera_distance = glm::length(glm::vec3(draw.model[3]) - camera->camera_pos);
            output->items.push_back(std::move(draw));
          }
          std::stable_sort(
            output->items.begin(),
            output->items.end(),
            [](const MaterialDraw<M>& a, const MaterialDraw<M>& b) {
              const bool a_blend = a.alpha_mode == AlphaMode::Blend;
              const bool b_blend = b.alpha_mode == AlphaMode::Blend;
              if (a_blend != b_blend) {
                return !a_blend;
              }
              return a_blend && a.camera_distance > b.camera_distance;
            }
          );
          return hierro::Ok();
        }
      )
      .template in_set<ExtractCoreSet>();

    app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
      auto* render = world.try_resource<RenderDevice>();
      if (!render) {
        return hierro::Ok();
      }
      auto& graph = render->graph();
      const auto hdr = graph.find_image(graph_slots::kHdrColor);
      if (!hdr) {
        graph.add_diagnostic(
          "custom_material skipped: missing " + std::string(graph_slots::kHdrColor)
        );
        return hierro::Ok();
      }
      const auto depth = graph.find_image(graph_slots::kMainDepth);
      const auto msaa = graph.find_image(graph_slots::kMsaaColor);
      const bool use_msaa = msaa && graph.image_samples(*msaa) != SampleCount::e1;
      const SampleCount samples = use_msaa ? graph.image_samples(*msaa) : SampleCount::e1;

      auto& pass = graph.add_pass("custom_material_" + std::to_string(entt::type_hash<M>::value()));
      pass.set_phase(render_phases::kTransparent);
      if (use_msaa) {
        pass.write_color(ColorAttachment { *msaa, LoadOp::eLoad, {}, *hdr });
      } else {
        pass.write_color(ColorAttachment { *hdr, LoadOp::eLoad, {} });
      }
      if (depth) {
        pass.write_depth(DepthAttachment { *depth, LoadOp::eLoad, 1.f, 0 });
      }
      const bool has_depth = depth.has_value();
      auto* pass_ptr = &pass;
      auto* world_ptr = &world;
      auto state = this->state_;
      pass.on_execute(
        [world_ptr, pass_ptr, state, samples, has_depth](RenderContext& ctx) -> hierro::Status {
          const auto* draws = world_ptr->try_resource<ExtractedMaterialDraws<M>>();
          const auto* assets = world_ptr->try_resource<Assets<M>>();
          auto* render = world_ptr->try_resource<RenderDevice>();
          if (!draws || !assets || !render || draws->items.empty()) {
            return hierro::Ok();
          }
          const auto& camera = world_ptr->resource<FrameCamera>();
          const auto* time = world_ptr->try_resource<Time>();
          CustomMaterialFrameUbo frame;
          frame.view = camera.view;
          frame.proj = camera.proj;
          frame.camera_pos = glm::vec4(camera.camera_pos, time ? time->elapsed_seconds : 0.f);
          HIERRO_ASSIGN_OR_RETURN(auto frame_address, ctx.upload_transient(frame));
          auto& resources = render->resources();
          for (const auto& draw : draws->items) {
            const auto* material = assets->get(draw.material);
            if (!material) {
              continue;
            }
            const auto alpha = material_detail::alpha_mode(*material);
            const auto cull = material_detail::cull_mode(*material);
            const bool write_depth = material_detail::depth_write(*material);
            const auto shader = material->shader_path().string();
            const std::string key = shader + "|" + std::to_string(static_cast<int>(alpha)) + "|"
              + std::to_string(static_cast<int>(cull)) + "|" + (write_depth ? "1" : "0");
            Pipeline* pipeline = nullptr;
            if (const auto found = state->pipelines.find(key); found != state->pipelines.end()) {
              pipeline = found->second;
            } else {
              GraphicsPipelineState pipeline_state {
                .cull_mode = cull,
                .depth_compare = CompareOp::eLessOrEqual,
                .depth_test = has_depth,
                .depth_write = has_depth && write_depth,
                .blend = alpha == AlphaMode::Blend ? BlendMode::eAlpha : BlendMode::eNone,
                .samples = samples,
              };
              auto created = pass_ptr->create_pipeline(material->shader_path(), pipeline_state);
              if (!created) {
                return std::unexpected(created.error());
              }
              pipeline = *created;
              state->pipelines.emplace(key, pipeline);
            }
            HIERRO_RETURN_IF_ERROR(ctx.bind_pipeline(pipeline));
            const auto material_data = material->uniform_data(resources);
            HIERRO_ASSIGN_OR_RETURN(auto material_address, ctx.upload_transient(material_data));
            ctx.push_data(
              CustomMaterialDrawPush {
                CustomMaterialPush { draw.model, frame_address, material_address },
                draw.mesh.verts,
                draw.mesh.indices,
              }
            );
            ctx.draw(draw.index_count);
          }
          return hierro::Ok();
        }
      );
      return hierro::Ok();
    });
    return hierro::Ok();
  }

private:
  struct State {
    std::unordered_map<std::string, Pipeline*> pipelines;
  };

  std::shared_ptr<State> state_;
};

} // namespace hierro
