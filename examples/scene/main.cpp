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
#include <hierro/ui/font.hpp>
#include <hierro/ui/ui_builder.hpp>
#include <hierro/ui/ui_hit_test.hpp>
#include <hierro/ui/ui_layout.hpp>
#include <hierro/ui/ui_render_plugin.hpp>
#ifdef HIERRO_DEBUG_UI
  #include <hierro/debug/debug_overlay_plugin.hpp>
  #include <hierro/debug/imgui_plugin.hpp>
#endif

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

struct HudState {
  hierro::FontAtlas font;
  hierro::MainRendererMode renderer = hierro::MainRendererMode::Deferred;
  bool pip_enabled = true;
  bool show_pip = true;
};

hierro::Status
setup_native_hud(hierro::World& world, hierro::MainRendererMode renderer, bool pip_enabled) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("native HUD requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto font, hierro::FontAtlas::create_builtin_bitmap(render->resources(), 2));
  world.insert_resource<HudState>(HudState { std::move(font), renderer, pip_enabled, true });
  return hierro::Ok();
}

void draw_native_hud(hierro::World& world) {
  auto* hud = world.try_resource<HudState>();
  auto* render = world.try_resource<hierro::RenderDevice>();
  auto* time = world.try_resource<hierro::Time>();
  if (!hud || !render || !time) {
    return;
  }
  const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
  const char* renderer = hud->renderer == hierro::MainRendererMode::Deferred
    ? "DEFERRED"
    : (hud->renderer == hierro::MainRendererMode::Forward ? "FORWARD" : "RAYTRACE");
  if (
    auto* input = world.try_resource<hierro::Input>(); input && input->just_pressed(hierro::Key::F2)
  ) {
    hud->show_pip = !hud->show_pip;
  }
  char label[64];
  std::snprintf(label, sizeof(label), "FPS %3.0f    %s", fps, renderer);
  const glm::vec2 text_size = hud->font.measure_text(label);
  const auto extent = render->get_renderer().get_extent();
  const int32_t width = std::max(180, int32_t(text_size.x) + 28);
  const int32_t x = std::max(12, int32_t(extent.width) - width - 20);
  const int32_t y = 18;
  hierro::UiLayoutNode root {
    .id = 1,
    .dir = hierro::UiLayoutDir::Row,
    .align = hierro::UiAlign::Center,
    .padding = hierro::UiEdges { 14.f, 0.f, 14.f, 0.f },
    .width = hierro::UiSize::fixed(float(width)),
    .height = hierro::UiSize::fixed(44.f),
  };
  root.children.push_back(
    hierro::UiLayoutNode {
      .id = 2,
      .width = hierro::UiSize::fixed(text_size.x),
      .height = hierro::UiSize::fixed(text_size.y),
    }
  );
  const auto layout = hierro::solve_ui_layout(
    root,
    hierro::UiRect {
      x,
      y,
      static_cast<uint32_t>(width),
      44,
    }
  );
  const auto bounds = layout.at(1);
  const auto text_bounds = layout.at(2);
  hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
  builder.add_backdrop_blur(bounds, glm::vec4(16.f), 8.f, 0x55141820u, 1.f, 0xffffff33u);
  builder.add_shadow(bounds, glm::vec4(16.f), glm::vec2(0.f, 4.f), 8.f, 0x00000080u);
  builder.add_rounded_rect(bounds, glm::vec4(16.f), 0x101820aau, 1.f, 0xffffff33u);
  builder.add_text(
    hud->font,
    glm::vec2(float(text_bounds.x), float(text_bounds.y) + hud->font.ascent()),
    label,
    0xffffffffu
  );
  if (hud->pip_enabled && hud->show_pip) {
    const auto pip_image = render->graph().find_image("camera.pip");
    if (pip_image) {
      const int32_t pip_width = 320;
      const int32_t pip_height = 180;
      const int32_t pip_x = std::max(12, int32_t(extent.width) - pip_width - 20);
      const int32_t pip_y = std::max(12, int32_t(extent.height) - pip_height - 20);
      const hierro::UiRect pip_bounds { pip_x, pip_y, pip_width, pip_height };
      builder.add_shadow(pip_bounds, glm::vec4(12.f), glm::vec2(0.f, 5.f), 10.f, 0x00000099u);
      builder.add_rounded_rect(pip_bounds, glm::vec4(12.f), 0x101820ccu, 1.f, 0xffffff44u);
      builder.add_graph_image(pip_bounds, *pip_image, glm::vec4(12.f), 0xffffffffu);
      builder.add_text(
        hud->font,
        glm::vec2(float(pip_x) + 8.f, float(pip_y) + hud->font.ascent() + 4.f),
        "PIP",
        0xffffffffu
      );
    }
  }
  if (auto* queue = world.try_resource<hierro::UiDrawQueue>(); queue) {
    builder.submit(*queue);
  }
  if (auto* hits = world.try_resource<hierro::UiHitTestQueue>(); hits) {
    hits->submit(
      hierro::UiHitRegion {
        .id = 0x48445231u,
        .z_layer = hierro::ui_layer::kOverlay,
        .bounds = bounds,
        .corner_radii = glm::vec4(16.f),
        .clip = {},
        .opaque_to_pointer = true,
      }
    );
  }
}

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

hierro::Status setup_sponza_environment(hierro::World& world) {
  auto camera_transform =
    hierro::Transform::looking_at({ 0.f, 2.f, 0.f }, { -8.f, 2.f, 0.f }, { 0.f, 1.f, 0.f });
  const auto camera_entity = world.spawn(camera_transform, hierro::Camera {}, hierro::FlyCamera {});
  auto& camera = world.registry().get<hierro::Camera>(camera_entity);
  camera.fov_y_deg = 65.f;
  camera.near_plane = 0.1f;
  camera.far_plane = 120.f;

  world.spawn(
    hierro::Transform::looking_at({ -2.f, 7.f, 1.f }, { -6.f, 1.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {
      .fov_y_deg = 55.f,
      .near_plane = 0.1f,
      .far_plane = 120.f,
      .active = true,
      .order = 1,
      .target =
        hierro::CameraTarget {
          .kind = hierro::CameraTargetKind::Image,
          .image_name = "camera.pip",
          .extent = { 384, 216 },
          .format = hierro::Format::eR8G8B8A8Srgb,
        },
      .clear_color = { 0.04f, 0.05f, 0.08f, 1.f },
    }
  );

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
      hierro::MeshRenderer { platform_mesh, materials.add(marble), true }
    );

    hierro::StandardMaterial chrome;
    chrome.base_color = { 0.92f, 0.89f, 0.84f, 1.f };
    chrome.metallic = 0.95f;
    chrome.roughness = 0.08f;
    world.spawn(
      hierro::Transform { .position = { -4.f, 0.69f, 0.f }, .scale = { 0.65f, 0.65f, 0.65f } },
      hierro::MeshRenderer { sphere_mesh, materials.add(chrome), true }
    );

    hierro::StandardMaterial warm_glass;
    warm_glass.base_color = { 0.95f, 0.45f, 0.18f, 0.35f };
    warm_glass.metallic = 0.0f;
    warm_glass.roughness = 0.08f;
    warm_glass.alpha_mode = hierro::AlphaMode::Blend;
    warm_glass.emissive = { 0.12f, 0.035f, 0.01f };
    const auto warm_glass_material = materials.add(warm_glass);

    hierro::StandardMaterial cool_glass;
    cool_glass.base_color = { 0.16f, 0.48f, 0.92f, 0.35f };
    cool_glass.metallic = 0.0f;
    cool_glass.roughness = 0.08f;
    cool_glass.alpha_mode = hierro::AlphaMode::Blend;
    cool_glass.emissive = { 0.02f, 0.06f, 0.14f };
    const auto cool_glass_material = materials.add(cool_glass);

    for (const auto& [material, z] :
         { std::pair { warm_glass_material, -2.2f }, std::pair { cool_glass_material, 2.2f } }) {
      world.spawn(
        hierro::Transform { .position = { -3.6f, 1.45f, z }, .scale = { 0.05f, 1.5f, 1.25f } },
        hierro::MeshRenderer { platform_mesh, material, true }
      );
    }

    hierro::StandardMaterial glass_sphere;
    glass_sphere.base_color = { 0.55f, 0.82f, 0.95f, 0.35f };
    glass_sphere.roughness = 0.08f;
    glass_sphere.alpha_mode = hierro::AlphaMode::Blend;
    glass_sphere.emissive = { 0.04f, 0.08f, 0.12f };
    world.spawn(
      hierro::Transform { .position = { -6.2f, 1.0f, 0.f }, .scale = { 0.8f, 0.8f, 0.8f } },
      hierro::MeshRenderer { sphere_mesh, materials.add(glass_sphere), true }
    );
  }

  for (uint32_t i = 0; i < 24; ++i) {
    const float x = -2.f - float(i / 2) * 2.f;
    const float z = (i % 2 == 0) ? 2.1f : -2.1f;
    world.spawn(
      hierro::Transform { .position = { x, 2.35f, z } },
      hierro::PointLight {
        .color = { 1.f, 0.62f + 0.05f * float(i % 3), 0.28f },
        .intensity = 18.f,
        .range = 7.f,
      }
    );
  }

  world.spawn(
    hierro::Transform::looking_at({ -3.5f, 5.5f, 3.2f }, { -4.f, 0.7f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::SpotLight {
      .color = { 1.f, 0.86f, 0.62f },
      .intensity = 120.f,
      .range = 18.f,
      .inner_cone_deg = 18.f,
      .outer_cone_deg = 34.f,
    }
  );
  world.spawn(
    hierro::Transform::looking_at({ -10.f, 4.8f, -3.4f }, { -12.f, 2.2f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::SpotLight {
      .color = { 1.f, 0.72f, 0.42f },
      .intensity = 90.f,
      .range = 16.f,
      .inner_cone_deg = 22.f,
      .outer_cone_deg = 40.f,
    }
  );
  return hierro::Ok();
}

struct SponzaLoadState {
  hierro::Handle<hierro::GltfScene> handle;
};

hierro::Status
setup_sponza(hierro::World& world, const std::filesystem::path& scene_path, bool sync_load) {
  if (sync_load) {
    ASSIGN_OR_RETURN(auto loaded, hierro::load_gltf(world, scene_path));
    (void)loaded;
  } else {
    auto* server = world.try_resource<hierro::AssetServer>();
    if (!server) {
      return hierro::FailedPrecondition("async Sponza loading requires AssetPlugin");
    }
    auto& state = world.ensure_resource<SponzaLoadState>();
    state.handle = server->load<hierro::GltfScene>(world, scene_path);
    if (!state.handle.valid()) {
      return hierro::FailedPrecondition("no glTF loader registered for async Sponza loading");
    }
  }
  return setup_sponza_environment(world);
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

  auto plugins = hierro::DefaultPlugins::build_default();
  if (!config.enable_shadows || config.renderer == hierro::MainRendererMode::RayTrace) {
    plugins.disable<hierro::CascadedShadowPlugin>();
  } else {
    hierro::CascadedShadowConfig shadows;
    shadows.cascade_count = std::clamp(config.shadow_cascades, 1u, 4u);
    shadows.debug_cascades = config.debug_shadow_cascades;
    plugins.set<hierro::CascadedShadowPlugin>(shadows);
  }
  if (!config.enable_clustered_lights) {
    plugins.disable<hierro::ClusteredLightPlugin>();
  }
  if (!config.enable_transparent_pbr || config.renderer == hierro::MainRendererMode::RayTrace) {
    plugins.disable<hierro::TransparentPbrPlugin>();
  }
  if (config.renderer == hierro::MainRendererMode::Deferred) {
    hierro::DeferredPbrConfig deferred;
    deferred.hdr_target = config.enable_post_process;
    plugins.replace<hierro::ForwardPbrPlugin, hierro::DeferredPbrPlugin>(deferred);
  } else if (config.renderer == hierro::MainRendererMode::Forward) {
    hierro::ForwardPbrConfig forward;
    forward.hdr_target = config.enable_post_process;
    forward.samples = config.aa == hierro::AntiAliasingMode::Msaa4x ? hierro::SampleCount::e4
                                                                    : hierro::SampleCount::e1;
    plugins.set<hierro::ForwardPbrPlugin>(forward);
  } else {
    plugins.disable<hierro::ForwardPbrPlugin>();
    plugins.disable<hierro::SkyboxPlugin>();
    plugins.add<hierro::RayTracingScenePlugin>().add<hierro::RayTracePbrPlugin>();
  }
  if (!config.enable_skybox || config.renderer == hierro::MainRendererMode::RayTrace) {
    plugins.disable<hierro::SkyboxPlugin>();
  }
  if (!config.enable_post_process) {
    plugins.disable<hierro::PostProcessPlugin>();
  } else {
    hierro::PostProcessConfig post;
    post.enable_bloom = config.enable_bloom;
    plugins.set<hierro::PostProcessPlugin>(post);
  }
  if (!config.enable_frustum_culling || config.renderer == hierro::MainRendererMode::RayTrace) {
    plugins.disable<hierro::FrustumCullingPlugin>();
  }
  if (!config.enable_occlusion_culling || config.renderer == hierro::MainRendererMode::RayTrace) {
    plugins.disable<hierro::OcclusionCullingPlugin>();
  } else if (
    config.occlusion_mode == hierro::OcclusionCullingMode::HiZ
    && config.aa != hierro::AntiAliasingMode::Msaa4x
  ) {
    plugins.disable<hierro::OcclusionCullingPlugin>();
    plugins.add<hierro::HiZPlugin>().add<hierro::HiZCullingPlugin>();
  } else if (config.occlusion_mode == hierro::OcclusionCullingMode::None) {
    plugins.disable<hierro::OcclusionCullingPlugin>();
  }
  if (
    config.enable_post_process && config.renderer != hierro::MainRendererMode::RayTrace
    && config.aa != hierro::AntiAliasingMode::Msaa4x
  ) {
    if (config.aa == hierro::AntiAliasingMode::Taa) {
      plugins.add<hierro::TaaPlugin>();
    }
    if (config.enable_ssr || config.enable_ssgi) {
      plugins.add<hierro::HiZPlugin>();
      if (config.enable_ssr) {
        plugins.add<hierro::SsrPlugin>();
      }
      if (config.enable_ssgi) {
        plugins.add<hierro::SsgiPlugin>();
      }
    }
    if (
      (config.enable_ssr && config.enable_ssr_rt_fallback)
      || (config.enable_ssgi && config.enable_ssgi_rt_fallback)
    ) {
      if (!plugins.contains<hierro::RayTracingScenePlugin>()) {
        plugins.add<hierro::RayTracingScenePlugin>();
      }
      if (config.enable_ssr && config.enable_ssr_rt_fallback) {
        plugins.add<hierro::SsrRtFallbackPlugin>();
      }
      if (config.enable_ssgi && config.enable_ssgi_rt_fallback) {
        plugins.add<hierro::SsgiRtFallbackPlugin>();
      }
    }
  }

  hierro::App app;
  const auto scene_path = *resolved;
  const bool pip_enabled = !no_pip && config.renderer != hierro::MainRendererMode::RayTrace;
  hierro::UiRenderConfig ui_config;
  if (pip_enabled) {
    ui_config.extra_read_image_names.push_back("camera.pip");
  }
  app.add_plugin<hierro::UiRenderPlugin>(ui_config);
#ifdef HIERRO_DEBUG_UI
  if (!no_debug_ui) {
    app.add_plugin<hierro::ImGuiPlugin>();
    app.add_plugin<hierro::DebugOverlayPlugin>();
  }
#else
  (void)no_debug_ui;
#endif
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
