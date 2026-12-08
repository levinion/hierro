#include <cstdio>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_components.hpp>

namespace {
struct Hud { entt::entity fps = entt::null; };

void setup_scene(hierro::World& world) {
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
    hierro::TemporalAntiAliasing {},
    hierro::Skybox {}
  );
  world.ensure_resource<hierro::Environment>();
  world.spawn(hierro::DirectionalLight {});

  const auto sponza = assets.load<hierro::GltfAsset>(world, "sponza/Sponza.gltf");
  world.spawn(hierro::Transform {}, hierro::SceneRoot { sponza });
  const auto fox = assets.load<hierro::GltfAsset>(world, "fox/Fox.glb");
  world.spawn(
    hierro::Transform::from_xyz(-2.1f, 0.04f, 0.75f).with_scale(0.011f),
    hierro::SceneRoot { fox }
  );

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
  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto plugins = hierro::DefaultPlugins {}
                   .set<hierro::AssetPlugin>(
                     hierro::AssetConfig { .roots = { HIERRO_EXAMPLE_ASSETS_DIR } }
                   )
                   .set<hierro::PbrPlugin>(pbr);

  hierro::App app;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [](hierro::World& world) { setup_scene(world); }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { update_hud(world); });
  EXIT_IF_ERROR(app.run());
}
