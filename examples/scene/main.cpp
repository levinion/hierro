#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_components.hpp>

namespace {

struct HudEntities {
  entt::entity fps = entt::null;
  entt::entity pip = entt::null;
  bool show_pip = true;
};

std::filesystem::path resolve_scene_path(const std::filesystem::path& requested) {
  const auto source_root =
    std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
  std::error_code error;
  const auto cwd = std::filesystem::current_path(error);
  for (const auto& candidate :
       { requested, source_root / requested, cwd / requested, cwd.parent_path() / requested }) {
    if (std::filesystem::is_regular_file(candidate, error) && !error) {
      return candidate.lexically_normal();
    }
  }
  return {};
}

hierro::Status setup_scene(hierro::World& world, const std::filesystem::path& fox_path) {
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 2.f, 0.f }, { -8.f, 2.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::perspective(65.f, 0.1f, 120.f),
    hierro::FlyCamera {},
    hierro::Bloom {},
    hierro::ScreenSpaceReflections {},
    hierro::ScreenSpaceGi {},
    hierro::TemporalAntiAliasing {}
  );
  world.spawn(
    hierro::Transform::looking_at({ -2.f, 7.f, 1.f }, { -6.f, 1.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::offscreen("camera.pip", { 384, 216 })
  );
  world.ensure_resource<hierro::Environment>().ibl_intensity = 0.35f;
  world.spawn(hierro::DirectionalLight {});

  ASSIGN_OR_RETURN(auto platform, hierro::add_mesh(world, hierro::MeshData::cube()));
  ASSIGN_OR_RETURN(auto sphere, hierro::add_mesh(world, hierro::MeshData::sphere()));
  const auto marble = hierro::add_material(
    world,
    hierro::StandardMaterial::pbr({ 0.045f, 0.038f, 0.032f, 1.f }, 0.15f, 0.06f)
  );
  const auto chrome = hierro::add_material(
    world,
    hierro::StandardMaterial::metal({ 0.92f, 0.89f, 0.84f, 1.f }, 0.08f)
  );
  const auto glass = hierro::add_material(
    world,
    hierro::StandardMaterial::glass({ 0.55f, 0.82f, 0.95f, 0.35f }, 0.08f, { 0.04f, 0.08f, 0.12f })
  );
  const auto place =
    [&](hierro::MeshHandle mesh, hierro::MaterialHandle material, hierro::Transform transform) {
      hierro::spawn_mesh(world, transform, mesh, material);
    };
  place(
    platform,
    marble,
    hierro::Transform::from_xyz(-4.f, 0.02f, 0.f).with_scale({ 6.f, 0.04f, 3.f })
  );
  place(sphere, chrome, hierro::Transform::from_xyz(-4.f, 0.69f, 0.f).with_scale(0.65f));
  place(sphere, glass, hierro::Transform::from_xyz(-6.2f, 1.f, 0.f).with_scale(0.8f));
  if (!fox_path.empty()) {
    // Khronos Fox is authored in centimetres; scale it onto the marble table.
    world.spawn(
      hierro::Transform::from_xyz(-2.1f, 0.04f, 0.75f)
        .with_rotation(glm::angleAxis(glm::radians(35.f), glm::vec3(0.f, 1.f, 0.f)))
        .with_scale(0.011f),
      hierro::SceneRoot { fox_path }
    );
  }
  return hierro::Ok();
}

hierro::Status setup_hud(hierro::World& world) {
  auto& hud = world.ensure_resource<HudEntities>();
  hud.fps = world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopRight, { 20.f, 18.f })
      .row()
      .center()
      .pad(hierro::UiEdges::symmetric(14.f, 10.f)),
    hierro::UiStyle::glass_pill(16.f),
    hierro::UiText { "FPS ---" },
    hierro::UiInteraction {}
  );
  hud.pip = world.spawn(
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
  world.set_parent(label, hud.pip);
  return hierro::Ok();
}

void update_hud(hierro::World& world) {
  auto* hud = world.try_resource<HudEntities>();
  auto* time = world.try_resource<hierro::Time>();
  if (!hud || !time) {
    return;
  }
  const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
  char label[32];
  std::snprintf(label, sizeof(label), "FPS %3.0f", fps);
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

} // namespace

int main(int argc, char** argv) {
  const auto requested = argc > 1 ? std::filesystem::path(argv[1])
                                  : std::filesystem::path("examples/assets/sponza/Sponza.gltf");
  const auto scene_path = resolve_scene_path(requested);
  if (scene_path.empty()) {
    std::fprintf(stderr, "Sponza glTF not found: %s\n", requested.string().c_str());
    return 1;
  }

  const auto fox_path = resolve_scene_path("examples/assets/fox/Fox.glb");
  auto plugins = hierro::DefaultPlugins::configure()
                   .renderer(hierro::MainRendererMode::Deferred)
                   .aa(hierro::AntiAliasingMode::Taa)
                   .occlusion(hierro::OcclusionCullingMode::HiZ)
                   .ssr(true)
                   .ssgi(true)
                   .build();

  hierro::App app;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path, fox_path](hierro::World& world) -> hierro::Status {
        world.spawn(hierro::Transform {}, hierro::SceneRoot { scene_path });
        return setup_scene(world, fox_path);
      }
    )
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) -> hierro::Status { return setup_hud(world); }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { update_hud(world); });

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
  EXIT_IF_ERROR(app.run());
}
