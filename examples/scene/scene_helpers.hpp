#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include <hierro/core/asset_server.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/font.hpp>
#include <hierro/ui/ui_builder.hpp>
#include <hierro/ui/ui_hit_test.hpp>
#include <hierro/ui/ui_layout.hpp>

namespace {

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
  const float capsule_height = std::max(44.f, text_size.y + 20.f);
  hierro::UiLayoutNode root {
    .id = 1,
    .dir = hierro::UiLayoutDir::Row,
    .align = hierro::UiAlign::Center,
    .padding = hierro::UiEdges { 14.f, 0.f, 14.f, 0.f },
    .width = hierro::UiSize::fixed(float(width)),
    .height = hierro::UiSize::fixed(capsule_height),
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
      static_cast<uint32_t>(capsule_height),
    }
  );
  const auto bounds = layout.at(1);
  const auto text_bounds = layout.at(2);
  hierro::UiBuilder builder(hierro::ui_layer::kOverlay);
  builder.add_backdrop_blur(bounds, glm::vec4(16.f), 8.f, 0x55141820u, 1.f, 0xffffff33u);
  builder.add_shadow(bounds, glm::vec4(16.f), glm::vec2(0.f, 4.f), 8.f, 0x00000080u);
  builder.add_rounded_rect(bounds, glm::vec4(16.f), 0x101820aau, 1.f, 0xffffff33u);
  builder
    .add_text(hud->font, glm::vec2(float(text_bounds.x), float(text_bounds.y)), label, 0xffffffffu);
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
      builder
        .add_text(hud->font, glm::vec2(float(pip_x) + 8.f, float(pip_y) + 4.f), "PIP", 0xffffffffu);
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

} // namespace
