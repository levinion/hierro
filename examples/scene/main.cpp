#include <glm/glm.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <hierro/hierro.hpp>
#include <hierro/default_plugins.hpp>
#include <hierro/core/asset_server.hpp>
#include <hierro/scene.hpp>
#include <hierro/scene/culling/culling_stats.hpp>
#include "scene_helpers.hpp"

namespace {

struct SceneOptions {
  hierro::MainRendererMode renderer = hierro::MainRendererMode::Deferred;
  hierro::AntiAliasingMode aa = hierro::AntiAliasingMode::Taa;
  hierro::RayTraceBackend rt_backend = hierro::RayTraceBackend::Auto;
  hierro::OcclusionCullingMode occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
  bool enable_shadows = true;
  bool enable_frustum_culling = true;
  bool enable_occlusion_culling = true;
  bool enable_skybox = true;
  bool enable_post_process = true;
  bool enable_bloom = true;
  bool enable_clustered_lights = true;
  bool enable_transparent_pbr = true;
  bool enable_ssr = true;
  bool enable_ssgi = true;
  bool enable_ssr_rt_fallback = false;
  bool enable_ssgi_rt_fallback = false;
  uint32_t shadow_cascades = 4;
  bool debug_shadow_cascades = false;
};

void print_usage() {
  std::fprintf(
    stderr,
    "usage: scene [options]\n"
    "  --scene <path/to/model.gltf>   default: examples/assets/sponza/Sponza.gltf\n"
    "  --renderer forward|deferred|raytrace\n"
    "  --rt-backend auto|hw|sw\n"
    "  --aa none|msaa|taa\n"
    "  --shadow-cascades 1..4  --debug-cascades\n"
    "  --culling none|frustum|occlusion|hiz|both  --log-culling\n"
    "  --sync-load                    block on glTF loading instead of using the background loader\n"
    "  --rt-fallback  --no-ssr-rt-fallback  --no-ssgi-rt-fallback  --no-rt-fallback\n"
    "  --no-debug-ui  --no-ssr  --no-ssgi  --no-pip\n"
    "  --no-shadows  --no-skybox  --no-post-process  --no-bloom\n"
  );
}
} // namespace

int main(int argc, char** argv) {
  SceneOptions config;
  config.renderer = hierro::MainRendererMode::Deferred;
  config.aa = hierro::AntiAliasingMode::Taa;
  config.enable_ssr = true;
  config.enable_ssgi = true;
#if defined(__APPLE__)
  constexpr bool default_rt_fallback = false;
#else
  constexpr bool default_rt_fallback = true;
#endif
  config.enable_ssr_rt_fallback = default_rt_fallback;
  config.enable_ssgi_rt_fallback = default_rt_fallback;
  bool log_culling = false;
  bool no_debug_ui = false;
  bool no_pip = false;
  bool sync_load = false;
  bool explicit_scene = false;
  bool aa_explicit = false;
  bool renderer_explicit = false;
  std::filesystem::path requested_scene = "examples/assets/sponza/Sponza.gltf";

  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (argument == "--help") {
      print_usage();
      return 0;
    }
    if (argument == "--scene" && i + 1 < argc) {
      requested_scene = argv[++i];
      explicit_scene = true;
    } else if (argument == "--renderer" && i + 1 < argc) {
      renderer_explicit = true;
      const std::string_view value(argv[++i]);
      if (value == "forward") {
        config.renderer = hierro::MainRendererMode::Forward;
      } else if (value == "deferred") {
        config.renderer = hierro::MainRendererMode::Deferred;
      } else if (value == "raytrace") {
        config.renderer = hierro::MainRendererMode::RayTrace;
      } else {
        print_usage();
        return 1;
      }
    } else if (argument == "--aa" && i + 1 < argc) {
      aa_explicit = true;
      const std::string_view value(argv[++i]);
      if (value == "none") {
        config.aa = hierro::AntiAliasingMode::None;
      } else if (value == "msaa") {
        config.aa = hierro::AntiAliasingMode::Msaa4x;
      } else if (value == "taa") {
        config.aa = hierro::AntiAliasingMode::Taa;
      } else {
        print_usage();
        return 1;
      }
    } else if (argument == "--rt-backend" && i + 1 < argc) {
      const std::string_view value(argv[++i]);
      if (value == "auto") {
        config.rt_backend = hierro::RayTraceBackend::Auto;
      } else if (value == "hw") {
        config.rt_backend = hierro::RayTraceBackend::Hardware;
      } else if (value == "sw") {
        config.rt_backend = hierro::RayTraceBackend::Software;
      } else {
        print_usage();
        return 1;
      }
    } else if (argument == "--shadow-cascades" && i + 1 < argc) {
      const int value = std::atoi(argv[++i]);
      config.shadow_cascades = static_cast<uint32_t>(std::clamp(value, 1, 4));
    } else if (argument == "--debug-cascades") {
      config.debug_shadow_cascades = true;
    } else if (argument == "--no-ssr") {
      config.enable_ssr = false;
    } else if (argument == "--no-ssgi") {
      config.enable_ssgi = false;
    } else if (argument == "--rt-fallback") {
      config.enable_ssr_rt_fallback = true;
      config.enable_ssgi_rt_fallback = true;
    } else if (argument == "--no-ssr-rt-fallback") {
      config.enable_ssr_rt_fallback = false;
    } else if (argument == "--no-ssgi-rt-fallback") {
      config.enable_ssgi_rt_fallback = false;
    } else if (argument == "--no-rt-fallback") {
      config.enable_ssr_rt_fallback = false;
      config.enable_ssgi_rt_fallback = false;
    } else if (argument == "--culling" && i + 1 < argc) {
      const std::string_view value(argv[++i]);
      if (value == "none") {
        config.enable_frustum_culling = false;
        config.enable_occlusion_culling = false;
        config.occlusion_mode = hierro::OcclusionCullingMode::None;
      } else if (value == "frustum") {
        config.enable_frustum_culling = true;
        config.enable_occlusion_culling = false;
        config.occlusion_mode = hierro::OcclusionCullingMode::None;
      } else if (value == "occlusion") {
        config.enable_frustum_culling = false;
        config.enable_occlusion_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
      } else if (value == "hiz") {
        config.enable_frustum_culling = true;
        config.enable_occlusion_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::HiZ;
      } else if (value == "both") {
        config.enable_frustum_culling = true;
        config.enable_occlusion_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
      } else {
        print_usage();
        return 1;
      }
    } else if (argument == "--log-culling") {
      log_culling = true;
    } else if (argument == "--sync-load") {
      sync_load = true;
    } else if (argument == "--no-debug-ui") {
      no_debug_ui = true;
    } else if (argument == "--no-pip") {
      no_pip = true;
    } else if (argument == "--no-shadows") {
      config.enable_shadows = false;
    } else if (argument == "--no-skybox") {
      config.enable_skybox = false;
    } else if (argument == "--no-post-process") {
      config.enable_post_process = false;
    } else if (argument == "--no-bloom") {
      config.enable_bloom = false;
    } else {
      print_usage();
      return 1;
    }
  }

  if (!config.enable_post_process) {
    config.enable_ssr = false;
    config.enable_ssgi = false;
    if (!aa_explicit) {
      config.aa = hierro::AntiAliasingMode::None;
    }
  }
  if (config.aa == hierro::AntiAliasingMode::Msaa4x) {
    config.enable_ssr = false;
    config.enable_ssgi = false;
    if (!renderer_explicit) {
      config.renderer = hierro::MainRendererMode::Forward;
    }
  }

  const auto resolved = resolve_scene_path(requested_scene, explicit_scene);
  if (!resolved) {
    std::fprintf(
      stderr,
      "error: %s: %s\n",
      hierro::to_string(resolved.error().code),
      resolved.error().message.c_str()
    );
    return 1;
  }

  auto configurator =
    hierro::DefaultPlugins::configure()
      .renderer(config.renderer)
      .aa(config.aa)
      .frustum_culling(config.enable_frustum_culling)
      .occlusion(
        config.enable_occlusion_culling ? config.occlusion_mode : hierro::OcclusionCullingMode::None
      )
      .clustered_lights(config.enable_clustered_lights)
      .transparent_pbr(config.enable_transparent_pbr)
      .skybox(config.enable_skybox)
      .post_process(config.enable_post_process, config.enable_bloom)
      .ssr(config.enable_ssr, config.enable_ssr_rt_fallback)
      .ssgi(config.enable_ssgi, config.enable_ssgi_rt_fallback)
      .debug_ui(!no_debug_ui);
  if (config.enable_shadows) {
    configurator.shadows(config.shadow_cascades, config.debug_shadow_cascades);
  } else {
    configurator.no_shadows();
  }
  auto plugins = configurator.build();

  hierro::App app;
  const auto scene_path = *resolved;
  const bool pip_enabled = !no_pip && config.renderer != hierro::MainRendererMode::RayTrace;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path, sync_load](hierro::World& world) -> hierro::Status {
        return setup_sponza(world, scene_path, sync_load);
      }
    )
    .add_system(
      hierro::Stage::Startup,
      [renderer = config.renderer, pip_enabled](hierro::World& world) -> hierro::Status {
        return setup_native_hud(world, renderer, pip_enabled);
      }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { draw_native_hud(world); })
    .add_system(
      hierro::Stage::Update,
      [cursor = hierro::EventCursor<hierro::AssetEvent<hierro::GltfScene>> {}](
        hierro::World& world
      ) mutable {
        auto* scenes = world.try_resource<hierro::Assets<hierro::GltfScene>>();
        if (!scenes) {
          return;
        }
        world.read_events(cursor, [&](const hierro::AssetEvent<hierro::GltfScene>& event) {
          if (
            event.kind != hierro::AssetEventKind::Added
            && event.kind != hierro::AssetEventKind::Modified
          ) {
            return;
          }
          const auto* scene = scenes->get(event.handle);
          if (!scene) {
            return;
          }
          std::fprintf(
            stderr,
            "[asset] glTF %s: entities=%u meshes=%u textures=%u load=%.1f ms\n",
            scene->path.filename().string().c_str(),
            scene->entity_count,
            scene->mesh_count,
            scene->texture_count,
            scene->elapsed_ms
          );
        });
      }
    )
    .reads<
      hierro::Events<hierro::AssetEvent<hierro::GltfScene>>,
      hierro::Assets<hierro::GltfScene>>()
    .add_system(
      hierro::Stage::Update,
      [](hierro::World& world) {
        auto* state = world.try_resource<SponzaLoadState>();
        auto* server = world.try_resource<hierro::AssetServer>();
        if (!state || !server || !state->handle.valid()) {
          return;
        }
        const auto load_state = server->load_state(state->handle);
        if (load_state == hierro::LoadState::Failed) {
          std::fprintf(
            stderr,
            "[asset] glTF load failed: %s\n",
            server->last_error(state->handle).c_str()
          );
          state->handle = {};
        }
      }
    )
    .add_system(hierro::Stage::Last, [log_culling, next_log = 0.0](hierro::World& world) mutable {
      if (!log_culling) {
        return;
      }
      const auto* time = world.try_resource<hierro::Time>();
      const auto* stats = world.try_resource<hierro::CullingStats>();
      if (!time || !stats || time->elapsed_seconds < next_log) {
        return;
      }
      next_log = time->elapsed_seconds + 1.0;
      std::fprintf(
        stderr,
        "[culling] total=%u frustum_culled=%u occlusion_culled=%u visible=%u\n",
        stats->total_draws,
        stats->frustum_culled,
        stats->occlusion_culled,
        stats->visible_draws
      );
    });
  if (pip_enabled) {
    hierro::SecondaryCameraConfig secondary;
    secondary.targets.push_back(
      hierro::SecondaryCameraTargetSpec {
        .image_name = "camera.pip",
        .extent = { 384, 216 },
        .format = hierro::Format::eR8G8B8A8Srgb,
        .draw_skybox = true,
      }
    );
    app.add_plugin<hierro::SecondaryCameraPlugin>(secondary);
  }
  if (config.renderer == hierro::MainRendererMode::RayTrace) {
    app.world().ensure_resource<hierro::RayTraceSettings>().requested_backend = config.rt_backend;
  }
  EXIT_IF_ERROR(app.run());
}
