#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/context.hpp"
#include "hierro/render/pass.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace hierro {
namespace {
  struct HizPush {
    uint32_t src_tex = UINT32_MAX;
    uint32_t src_samp = UINT32_MAX;
    int32_t src_width = 1;
    int32_t src_height = 1;
    uint32_t base = 0;
  };

  static_assert(sizeof(HizPush) == 20);
} // namespace

HiZPlugin::HiZPlugin(HizConfig config) : config_(std::move(config)) {}

std::string_view HiZPlugin::name() const {
  return "hiz";
}

std::vector<PluginId> HiZPlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status HiZPlugin::build(App& app) {
  app.add_system(Stage::Startup, [this](World& world) -> hierro::Status {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    auto& graph = render->graph();
    const auto& targets = world.ensure_resource<SceneTargets>();
    auto& hiz_targets = world.ensure_resource<HiZTargets>();
    const auto depth = targets.main_depth;
    if (depth == ImageId{} || targets.msaa_color != ImageId{}) {
      return hierro::Ok();
    }
    hiz_targets.levels.clear();
    hiz_targets.passes.clear();
    auto* world_ptr = &world;
    constexpr uint32_t kHiZLevels = 6;
    std::array<ImageId, kHiZLevels> hiz {};
    const std::array<uint32_t, kHiZLevels> divisors { 2, 4, 8, 16, 32, 64 };
    for (uint32_t i = 0; i < hiz.size(); ++i) {
      hiz[i] = graph.add_color_target_scaled(Format::eR32G32Sfloat, divisors[i]);
      graph.set_debug_name(hiz[i], "scene.hiz." + std::to_string(i));
      hiz_targets.levels.push_back(hiz[i]);
    }

    const auto add_hiz_pass = [&](
                                std::string name,
                                ImageId source,
                                ImageId destination,
                                uint32_t source_divisor,
                                bool base
                              ) {
      auto& pass = graph.add_pass(std::move(name));
      pass.set_phase(render_phases::kGBuffer);
      hiz_targets.passes.push_back(pass.id());
      pass.read(source);
      pass.write_color(ColorAttachment { destination, LoadOp::eClear, { 1.f, 1.f, 0.f, 1.f } });
      auto status = pass.attach_pipeline(
        this->config_.shader_path,
        GraphicsPipelineState { .cull_mode = CullMode::eNone }
      );
      if (!status) {
        return status;
      }
      pass.on_execute(
        [world_ptr, source, source_divisor, base](RenderContext& ctx) -> hierro::Status {
          HIERRO_ASSIGN_OR_RETURN(auto sampled_source, ctx.sampled(source));
          const auto extent = world_ptr->resource<RenderDevice>().get_renderer().get_extent();
          const uint32_t source_width = std::max(1u, extent.width / source_divisor);
          const uint32_t source_height = std::max(1u, extent.height / source_divisor);
          ctx.push_data(
            HizPush {
              sampled_source.image,
              sampled_source.sampler,
              static_cast<int32_t>(source_width),
              static_cast<int32_t>(source_height),
              base ? 1u : 0u,
            }
          );
          ctx.draw(3);
          return hierro::Ok();
        }
      );
      return hierro::Ok();
    };

    HIERRO_RETURN_IF_ERROR(add_hiz_pass("hiz_0", depth, hiz[0], 1, true));
    for (uint32_t i = 1; i < hiz.size(); ++i) {
      HIERRO_RETURN_IF_ERROR(
        add_hiz_pass("hiz_" + std::to_string(i), hiz[i - 1], hiz[i], divisors[i - 1], false)
      );
    }
    return hierro::Ok();
  })
    .in_set<render_startup_sets::PostMain>()
    .in_set<HiZPlugin>();
  app
    .add_system(
      Stage::RenderExtract,
      [](World& world) -> hierro::Status {
        auto* render = world.try_resource<RenderDevice>();
        if (!render) {
          return hierro::Ok();
        }
        const auto* culling = world.try_resource<OcclusionCullingInfo>();
        const auto* culling_settings = world.try_resource<HiZCullingSettings>();
        bool needed =
          culling && culling->two_phase_hiz && (!culling_settings || culling_settings->enabled);
        const auto camera = scene_internal::find_primary_camera_entity(world);
        if (!needed && camera != entt::null) {
          const auto* ssr = world.registry().try_get<ScreenSpaceReflections>(camera);
          const auto* ssgi = world.registry().try_get<ScreenSpaceGi>(camera);
          needed = (ssr && ssr->enabled) || (ssgi && ssgi->enabled);
        }
        auto& graph = render->graph();
        const auto& hiz_targets = world.ensure_resource<HiZTargets>();
        for (const auto id : hiz_targets.passes) {
          if (auto* pass = graph.pass(id); pass) {
            pass->set_enabled(needed);
          }
        }
        return hierro::Ok();
      }
    )
    .after<ExtractCoreSet>();
  return hierro::Ok();
}

} // namespace hierro
