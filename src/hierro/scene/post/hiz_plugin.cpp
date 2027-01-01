#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/internal/screen_space_effect.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/render/rhi/context.hpp"
#include "hierro/render/rhi/pass.hpp"
#include "hierro/render/app/render_plugin.hpp"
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
    uint32_t dst_storage[5] {};
  };

  static_assert(sizeof(HizPush) == 36);
  static_assert(sizeof(HizPush) <= 128);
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
      hiz[i] = graph.add_storage_target_scaled(Format::eR32G32Sfloat, divisors[i]);
      graph.set_debug_name(hiz[i], "scene.hiz." + std::to_string(i));
      hiz_targets.levels.push_back(hiz[i]);
    }

    auto& build = graph.add_pass("hiz_build");
    build.set_phase(render_phases::kGBuffer);
    hiz_targets.passes.push_back(build.id());
    build.read(depth);
    for (uint32_t i = 0; i < 5; ++i) {
      build.write(hiz[i]);
    }
    HIERRO_RETURN_IF_ERROR(
      build.attach_compute_pipeline(this->config_.shader_path, "buildMain")
    );
    build.on_execute([world_ptr, depth, hiz](RenderContext& ctx) -> hierro::Status {
      const auto extent = world_ptr->resource<RenderDevice>().graph().render_extent();
      HIERRO_ASSIGN_OR_RETURN(auto source, ctx.sampled(depth));
      HizPush push;
      push.src_tex = source.image;
      push.src_samp = source.sampler;
      push.src_width = static_cast<int32_t>(extent.width);
      push.src_height = static_cast<int32_t>(extent.height);
      for (uint32_t i = 0; i < 5; ++i) {
        HIERRO_ASSIGN_OR_RETURN(auto destination, ctx.storage(hiz[i]));
        push.dst_storage[i] = destination;
      }
      ctx.push_data(push);
      const uint32_t width = std::max(1u, extent.width / 2u);
      const uint32_t height = std::max(1u, extent.height / 2u);
      return ctx.dispatch_2d(width, height, 16u, 16u);
    });

    auto& hiz5 = graph.add_pass("hiz_5");
    hiz5.set_phase(render_phases::kGBuffer);
    hiz5.after(build);
    hiz_targets.passes.push_back(hiz5.id());
    hiz5.read(hiz[4]);
    hiz5.write(hiz[5]);
    HIERRO_RETURN_IF_ERROR(
      hiz5.attach_compute_pipeline(this->config_.shader_path, "downsampleMain")
    );
    hiz5.on_execute([world_ptr, hiz](RenderContext& ctx) -> hierro::Status {
      const auto extent = world_ptr->resource<RenderDevice>().graph().render_extent();
      HIERRO_ASSIGN_OR_RETURN(auto source, ctx.sampled(hiz[4]));
      HIERRO_ASSIGN_OR_RETURN(auto destination, ctx.storage(hiz[5]));
      HizPush push;
      push.src_tex = source.image;
      push.src_samp = source.sampler;
      push.src_width = static_cast<int32_t>(std::max(1u, extent.width / 32u));
      push.src_height = static_cast<int32_t>(std::max(1u, extent.height / 32u));
      push.dst_storage[0] = destination;
      ctx.push_data(push);
      const uint32_t width = std::max(1u, extent.width / 64u);
      const uint32_t height = std::max(1u, extent.height / 64u);
      return ctx.dispatch_2d(width, height, 8u, 8u);
    });
    return hierro::Ok();
  })
    .in_set<render_startup_sets::PostMain>()
    .in_set<HiZBuildSet>();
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
          const auto* ao = world.registry().try_get<AmbientOcclusion>(camera);
          needed = (ssr && ssr->enabled) || (ssgi && ssgi->enabled) || (ao && ao->enabled);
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
