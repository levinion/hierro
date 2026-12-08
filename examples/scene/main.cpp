#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_components.hpp>

namespace {
struct Hud { entt::entity fps = entt::null; };

std::filesystem::path resolve_scene_path(const std::filesystem::path& requested) {
  const auto root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
  std::error_code error;
  const auto cwd = std::filesystem::current_path(error);
  for (const auto& candidate :
       { requested, root / requested, cwd / requested, cwd.parent_path() / requested }) {
    if (std::filesystem::is_regular_file(candidate, error) && !error) return candidate.lexically_normal();
  }
  return {};
}

void setup_scene(
  hierro::World& world,
  const std::filesystem::path& scene_path,
  const std::filesystem::path& fox_path
) {
  auto& assets = world.resource<hierro::AssetServer>();
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 2.f, 0.f }, { -8.f, 2.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::perspective(65.f, 0.1f, 120.f),
    hierro::FlyCamera {},
    hierro::Bloom {},
    hierro::AmbientOcclusion {},
    hierro::ScreenSpaceShadows {},
    hierro::ScreenSpaceReflections {},
    hierro::ScreenSpaceGi {},
    hierro::TemporalAntiAliasing {}
  );
  world.ensure_resource<hierro::Environment>();
  world.spawn(hierro::DirectionalLight {});

  const auto sponza = assets.load<hierro::GltfAsset>(world, scene_path);
  world.spawn(hierro::Transform {}, hierro::SceneRoot { sponza });
  if (!fox_path.empty()) {
    const auto fox = assets.load<hierro::GltfAsset>(world, fox_path);
    world.spawn(hierro::Transform::from_xyz(-2.1f, 0.04f, 0.75f).with_scale(0.011f),
                hierro::SceneRoot { fox });
  }

  auto& hud = world.ensure_resource<Hud>();
  hud.fps = world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopRight, { 20.f, 18.f })
      .row()
      .center()
      .pad(hierro::UiEdges::symmetric(14.f, 10.f)),
    hierro::UiStyle::glass_pill(16.f),
    hierro::UiText { "FPS ---" },
    hierro::UiInteraction {}
  );
}
void update_hud(hierro::World& world) {
  auto* hud = world.try_resource<Hud>();
  auto* time = world.try_resource<hierro::Time>();
  if (!hud || !time) return;
  if (auto* text = world.registry().try_get<hierro::UiText>(hud->fps); text) {
    const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
    char label[32];
    std::snprintf(label, sizeof(label), "FPS %3.0f", fps);
    text->text = label;
  }
}
} // namespace

int main() {
  const auto scene_path = resolve_scene_path("examples/assets/sponza/Sponza.gltf");
  if (scene_path.empty()) {
    hierro::log::error("scene", "Sponza glTF not found");
    return 1;
  }
  const auto fox_path = resolve_scene_path("examples/assets/fox/Fox.glb");

  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto plugins = hierro::DefaultPlugins {}.set<hierro::PbrPlugin>(pbr);

  hierro::App app;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path, fox_path](hierro::World& world) {
        setup_scene(world, scene_path, fox_path);
      }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { update_hud(world); });
  EXIT_IF_ERROR(app.run());
}
