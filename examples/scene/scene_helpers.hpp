#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_components.hpp>

namespace {

struct HudEntities {
  hierro::MainRendererMode renderer = hierro::MainRendererMode::Deferred;
  entt::entity fps = entt::null;
  entt::entity pip = entt::null;
  bool show_pip = true;
};

hierro::Status
setup_native_hud(hierro::World& world, hierro::MainRendererMode renderer, bool pip_enabled) {
  auto& hud = world.ensure_resource<HudEntities>();
  hud.renderer = renderer;
  hud.fps = world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopRight, { 20.f, 18.f })
      .row()
      .center()
      .pad(hierro::UiEdges::symmetric(14.f, 13.f)),
    hierro::UiStyle::glass_pill(16.f),
    hierro::UiText { "FPS ---    DEFERRED" },
    hierro::UiInteraction {}
  );
  if (pip_enabled) {
    const auto card = world.spawn(
      hierro::UiNode::anchored(hierro::UiAnchor::BottomRight, { 20.f, 20.f })
        .size(320.f, 180.f)
        .pad(hierro::UiEdges::all(8.f))
        .clip(),
      hierro::UiStyle::card(12.f),
      hierro::UiGraphImage { "camera.pip" }
    );
    const auto label = world.spawn(
      hierro::UiNode {}.pad(hierro::UiEdges::all(5.f)),
      hierro::UiStyle::solid(0x101820aau, 6.f),
      hierro::UiText { "PIP" }
    );
    world.set_parent(label, card);
    hud.pip = card;
  }
  return hierro::Ok();
}

void update_native_hud(hierro::World& world) {
  auto* hud = world.try_resource<HudEntities>();
  auto* time = world.try_resource<hierro::Time>();
  if (!hud || !time) {
    return;
  }
  const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
  const char* renderer = hud->renderer == hierro::MainRendererMode::Deferred
    ? "DEFERRED"
    : (hud->renderer == hierro::MainRendererMode::Forward ? "FORWARD" : "RAYTRACE");
  char label[64];
  std::snprintf(label, sizeof(label), "FPS %3.0f    %s", fps, renderer);
  if (auto* text = world.registry().try_get<hierro::UiText>(hud->fps); text) {
    text->text = label;
  }
  if (
    auto* input = world.try_resource<hierro::Input>(); input && input->just_pressed(hierro::Key::F2)
  ) {
    hud->show_pip = !hud->show_pip;
    if (auto* node = world.registry().try_get<hierro::UiNode>(hud->pip); node) {
      node->visible = hud->show_pip;
    }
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
  world
    .spawn(camera_transform, hierro::Camera::perspective(65.f, 0.1f, 120.f), hierro::FlyCamera {});

  world.spawn(
    hierro::Transform::looking_at({ -2.f, 7.f, 1.f }, { -6.f, 1.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::offscreen("camera.pip", { 384, 216 })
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

  ASSIGN_OR_RETURN(auto platform_mesh, hierro::add_mesh(world, hierro::MeshData::cube()));
  ASSIGN_OR_RETURN(auto sphere_mesh, hierro::add_mesh(world, hierro::MeshData::sphere()));

  const auto marble = hierro::add_material(
    world,
    hierro::StandardMaterial::pbr({ 0.045f, 0.038f, 0.032f, 1.f }, 0.15f, 0.06f)
  );
  hierro::spawn_mesh(
    world,
    hierro::Transform::from_xyz(-4.f, 0.02f, 0.f).with_scale({ 6.f, 0.04f, 3.f }),
    platform_mesh,
    marble
  );

  const auto chrome = hierro::add_material(
    world,
    hierro::StandardMaterial::metal({ 0.92f, 0.89f, 0.84f, 1.f }, 0.08f)
  );
  hierro::spawn_mesh(
    world,
    hierro::Transform::from_xyz(-4.f, 0.69f, 0.f).with_scale({ 0.65f, 0.65f, 0.65f }),
    sphere_mesh,
    chrome
  );

  const auto warm_glass = hierro::add_material(
    world,
    hierro::StandardMaterial::glass({ 0.95f, 0.45f, 0.18f, 0.35f }, 0.08f, { 0.12f, 0.035f, 0.01f })
  );
  const auto cool_glass = hierro::add_material(
    world,
    hierro::StandardMaterial::glass({ 0.16f, 0.48f, 0.92f, 0.35f }, 0.08f, { 0.02f, 0.06f, 0.14f })
  );
  for (const auto& [material, z] :
       { std::pair { warm_glass, -2.2f }, std::pair { cool_glass, 2.2f } }) {
    hierro::spawn_mesh(
      world,
      hierro::Transform::from_xyz(-3.6f, 1.45f, z).with_scale({ 0.05f, 1.5f, 1.25f }),
      platform_mesh,
      material
    );
  }

  const auto glass_sphere = hierro::add_material(
    world,
    hierro::StandardMaterial::glass({ 0.55f, 0.82f, 0.95f, 0.35f }, 0.08f, { 0.04f, 0.08f, 0.12f })
  );
  hierro::spawn_mesh(
    world,
    hierro::Transform::from_xyz(-6.2f, 1.0f, 0.f).with_scale({ 0.8f, 0.8f, 0.8f }),
    sphere_mesh,
    glass_sphere
  );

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

} // namespace
