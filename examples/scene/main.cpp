#include <cstdio>
#include <filesystem>
#include <string_view>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include "scene_helpers.hpp"

namespace {

struct SceneOptions {
  hierro::MainRendererMode renderer = hierro::MainRendererMode::Deferred;
  hierro::AntiAliasingMode aa = hierro::AntiAliasingMode::Taa;
  hierro::RayTraceBackend rt_backend = hierro::RayTraceBackend::Auto;
  hierro::OcclusionCullingMode occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
  bool frustum_culling = true;
};

void print_usage() {
  std::fprintf(
    stderr,
    "usage: scene [options]\n"
    "  --scene <path/to/model.gltf>   default: examples/assets/sponza/Sponza.gltf\n"
    "  --renderer forward|deferred|raytrace\n"
    "  --aa none|msaa|taa\n"
    "  --culling none|frustum|occlusion|hiz|both\n"
    "  --rt-backend auto|hw|sw\n"
    "  --sync-load                    block on glTF loading instead of using the background loader\n"
    "  --help\n"
  );
}

} // namespace

int main(int argc, char** argv) {
  SceneOptions config;
  bool sync_load = false;
  bool explicit_scene = false;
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
    } else if (argument == "--culling" && i + 1 < argc) {
      const std::string_view value(argv[++i]);
      if (value == "none") {
        config.frustum_culling = false;
        config.occlusion_mode = hierro::OcclusionCullingMode::None;
      } else if (value == "frustum") {
        config.frustum_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::None;
      } else if (value == "occlusion") {
        config.frustum_culling = false;
        config.occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
      } else if (value == "hiz") {
        config.frustum_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::HiZ;
      } else if (value == "both") {
        config.frustum_culling = true;
        config.occlusion_mode = hierro::OcclusionCullingMode::HardwareQuery;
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
    } else if (argument == "--sync-load") {
      sync_load = true;
    } else {
      print_usage();
      return 1;
    }
  }

  if (config.aa == hierro::AntiAliasingMode::Msaa4x && !renderer_explicit) {
    config.renderer = hierro::MainRendererMode::Forward;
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

#if defined(__APPLE__)
  constexpr bool default_rt_fallback = false;
#else
  constexpr bool default_rt_fallback = true;
#endif
  auto plugins = hierro::DefaultPlugins::configure()
                   .renderer(config.renderer)
                   .aa(config.aa)
                   .frustum_culling(config.frustum_culling)
                   .occlusion(config.occlusion_mode)
                   .ssr(true, default_rt_fallback)
                   .ssgi(true, default_rt_fallback)
                   .build();

  hierro::App app;
  const auto scene_path = *resolved;
  const bool pip_enabled = config.renderer != hierro::MainRendererMode::RayTrace;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path, sync_load](hierro::World& world) -> hierro::Status {
        world.spawn(
          hierro::Transform {},
          hierro::SceneRoot { scene_path, sync_load },
          hierro::Name { "Sponza" }
        );
        return setup_sponza_environment(world);
      }
    )
    .add_system(
      hierro::Stage::Startup,
      [renderer = config.renderer, pip_enabled](hierro::World& world) -> hierro::Status {
        return setup_native_hud(world, renderer, pip_enabled);
      }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { update_native_hud(world); });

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
