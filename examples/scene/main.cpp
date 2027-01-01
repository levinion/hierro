#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_element.hpp>

namespace {
void setup_scene(hierro::World& world) {
  auto& assets = world.resource<hierro::AssetServer>();
  const auto env =
    assets.load<hierro::EnvironmentMapAsset>(world, "env/venice_sunset_1k.hdr");
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 2.f, 0.f }, { -8.f, 2.f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera::perspective(65.f, 0.1f, 120.f),
    hierro::FreeCamera {},
    hierro::Bloom {},
    hierro::AmbientOcclusion {},
    hierro::ContactShadows {},
    hierro::ScreenSpaceReflections {},
    hierro::ScreenSpaceGi {},
    hierro::TemporalAntiAliasing {},
    hierro::Skybox {},
    hierro::EnvironmentMap { env, 1.0f }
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
  hierro::apply_render_quality(world, hierro::RenderQuality::High);

  hierro::ui::pill(world)
    .anchor(hierro::UiAnchor::TopLeft, { 16.f, 16.f })
    .bind_text([](const hierro::World& current) -> std::string {
      const auto* stats = current.try_resource<hierro::FrameStats>();
      if (!stats || !stats->has_sample) {
        return "FPS ---";
      }
      return hierro::format("FPS {:3.0f}", stats->fps_avg);
    })
    .transient();
}

void quit_on_escape(hierro::World& world) {
  auto* input = world.try_resource<hierro::Input>();
  auto* capture = world.try_resource<hierro::UiInputCapture>();
  if (!input || (capture && capture->want_keyboard)) {
    return;
  }
  if (input->just_pressed(hierro::Key::Escape)) {
    world.send_event(hierro::AppExit { 0 });
  }
}

} // namespace

int main() {
  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto plugins =
    hierro::DefaultPlugins {}
      .set<hierro::AssetPlugin>(hierro::AssetConfig { .roots = { HIERRO_EXAMPLE_ASSETS_DIR } })
      .set<hierro::PbrPlugin>(pbr);

  hierro::App app;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FreeCameraPlugin>()
    .add_system(hierro::Stage::Startup, setup_scene)
    .add_system(hierro::Stage::Update, quit_on_escape);
  HIERRO_EXIT_IF_ERROR(app.run());
}
