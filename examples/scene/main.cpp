#include <glm/glm.hpp>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/scene/culling/culling_stats.hpp>
#include <hierro/ui/ui_render_plugin.hpp>
#ifdef HIERRO_DEBUG_UI
  #include <hierro/debug/debug_overlay_plugin.hpp>
  #include <hierro/debug/imgui_plugin.hpp>
#endif

namespace {

std::filesystem::path source_root() {
  const auto file = std::filesystem::path(__FILE__);
  return file.parent_path().parent_path().parent_path();
}

bool is_file(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && !error;
}

hierro::StatusOr<std::filesystem::path>
resolve_scene_path(const std::filesystem::path& requested, bool explicit_path) {
  std::error_code error;
  const auto cwd = std::filesystem::current_path(error);
  std::vector<std::filesystem::path> candidates;
  if (explicit_path) {
    candidates.push_back(requested);
    if (!cwd.empty() && requested.is_relative()) {
      candidates.push_back(cwd / requested);
    }
    if (requested.is_relative()) {
      candidates.push_back(source_root() / requested);
    }
  } else {
    candidates.push_back(requested);
    if (!cwd.empty()) {
      candidates.push_back(cwd / requested);
      candidates.push_back(cwd / ".." / requested);
      candidates.push_back(cwd / ".." / ".." / requested);
      candidates.push_back(cwd / ".." / ".." / ".." / requested);
    }
    candidates.push_back(source_root() / requested);
  }
  for (const auto& candidate : candidates) {
    if (is_file(candidate)) {
      return candidate.lexically_normal();
    }
  }
  return hierro::NotFound(
    "Sponza glTF not found: " + requested.string()
    + "\nrun ./scripts/fetch_sponza.sh to download examples/assets/sponza/"
  );
}

hierro::Status setup_sponza(hierro::World& world, const std::filesystem::path& scene_path) {
  ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(world, scene_path));
  (void)loaded;

  auto camera_transform =
    hierro::Transform::looking_at({ 0.f, 2.f, 0.f }, { -8.f, 2.f, 0.f }, { 0.f, 1.f, 0.f });
  const auto camera_entity = world.spawn(camera_transform, hierro::Camera {}, hierro::FlyCamera {});
  auto& camera = world.registry().get<hierro::Camera>(camera_entity);
  camera.fov_y_deg = 65.f;
  camera.near_plane = 0.1f;
  camera.far_plane = 120.f;

  auto& environment = world.ensure_resource<hierro::Environment>();
  environment.ibl_intensity = 0.35f;

  world.spawn(
    hierro::DirectionalLight {
      .direction = { -0.4f, -1.f, -0.25f },
      .color = { 1.f, 0.94f, 0.82f },
      .intensity = 5.0f,
      .cast_shadows = true,
      .shadow_max_distance = 80.f,
      .shadow_bias = 0.0005f,
    }
  );

  if (auto* render = world.try_resource<hierro::RenderDevice>()) {
    ASSIGN_OR_RETURN(
      auto platform_mesh,
      render->resources().add_mesh("screen_marble_platform", hierro::MeshData::cube())
    );
    ASSIGN_OR_RETURN(
      auto sphere_mesh,
      render->resources().add_mesh("screen_metal_sphere", hierro::MeshData::sphere())
    );
    auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();

    hierro::StandardMaterial marble;
    marble.base_color = { 0.045f, 0.038f, 0.032f, 1.f };
    marble.metallic = 0.15f;
    marble.roughness = 0.06f;
    world.spawn(
      hierro::Transform { .position = { -4.f, 0.02f, 0.f }, .scale = { 6.f, 0.04f, 3.f } },
      hierro::MeshRenderer { platform_mesh, {}, {}, true, materials.add(marble) }
    );

    hierro::StandardMaterial chrome;
    chrome.base_color = { 0.92f, 0.89f, 0.84f, 1.f };
    chrome.metallic = 0.95f;
    chrome.roughness = 0.08f;
    world.spawn(
      hierro::Transform { .position = { -4.f, 0.69f, 0.f }, .scale = { 0.65f, 0.65f, 0.65f } },
      hierro::MeshRenderer { sphere_mesh, {}, {}, true, materials.add(chrome) }
    );
  }

  struct FireLight {
    glm::vec3 position;
    glm::vec3 color;
    float intensity;
    float range;
  };

  const FireLight fires[] = {
    { { -8.f, 1.2f, 0.f }, { 1.f, 0.34f, 0.08f }, 28.f, 11.f },
    { { 8.f, 1.2f, 0.f }, { 1.f, 0.4f, 0.12f }, 24.f, 10.f },
    { { 0.f, 1.2f, -5.f }, { 0.95f, 0.24f, 0.06f }, 20.f, 9.f },
  };
  for (const auto& fire : fires) {
    world.spawn(
      hierro::Transform { .position = fire.position },
      hierro::PointLight {
        .color = fire.color,
        .intensity = fire.intensity,
        .range = fire.range,
      }
    );
  }
  return hierro::Ok();
}

void print_usage() {
  std::fprintf(
    stderr,
    "usage: scene [options]\n"
    "  --scene <path/to/model.gltf>   default: examples/assets/sponza/Sponza.gltf\n"
    "  --renderer forward|deferred|raytrace\n"
    "  --rt-backend auto|hw|sw\n"
    "  --aa none|msaa|taa\n"
    "  --shadow-cascades 1..4  --debug-cascades\n"
    "  --culling none|frustum|occlusion|both  --log-culling\n"
    "  --no-debug-ui  --no-ssr  --no-ssgi\n"
    "  --no-shadows  --no-skybox  --no-post-process  --no-bloom\n"
  );
}
} // namespace

int main(int argc, char** argv) {
  hierro::DefaultPluginsConfig config;
  config.renderer = hierro::MainRendererMode::Deferred;
  config.aa = hierro::AntiAliasingMode::Taa;
  config.enable_ssr = true;
  config.enable_ssgi = true;
  bool log_culling = false;
  bool no_debug_ui = false;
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
    } else if (argument == "--culling" && i + 1 < argc) {
      const std::string_view value(argv[++i]);
      if (value == "none") {
        config.enable_frustum_culling = false;
        config.enable_occlusion_culling = false;
      } else if (value == "frustum") {
        config.enable_frustum_culling = true;
        config.enable_occlusion_culling = false;
      } else if (value == "occlusion") {
        config.enable_frustum_culling = false;
        config.enable_occlusion_culling = true;
      } else if (value == "both") {
        config.enable_frustum_culling = true;
        config.enable_occlusion_culling = true;
      } else {
        print_usage();
        return 1;
      }
    } else if (argument == "--log-culling") {
      log_culling = true;
    } else if (argument == "--no-debug-ui") {
      no_debug_ui = true;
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

  hierro::App app;
  const auto scene_path = *resolved;
  app.add_plugin<hierro::UiRenderPlugin>();
#ifdef HIERRO_DEBUG_UI
  if (!no_debug_ui) {
    app.add_plugin<hierro::ImGuiPlugin>();
    app.add_plugin<hierro::DebugOverlayPlugin>();
  }
#else
  (void)no_debug_ui;
#endif
  app.add_plugin<hierro::DefaultPlugins>(config)
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path](hierro::World& world) -> hierro::Status {
        return setup_sponza(world, scene_path);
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
  EXIT_IF_ERROR(app.run());
}
