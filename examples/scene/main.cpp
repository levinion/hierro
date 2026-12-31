#include <cstdio>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#ifdef HIERRO_HAS_IPC
  #include <hierro/ipc/remote_plugin.hpp>
#endif
#include <hierro/ui/ui_components.hpp>

namespace {
struct Hud {
  entt::entity fps = entt::null;
};

void setup_scene(hierro::World& world) {
#ifdef HIERRO_HAS_IPC
  if (auto* remote = world.try_resource<hierro::RemoteServer>()) {
    remote->register_component<hierro::Transform>("Transform");
    remote->register_component<hierro::AmbientOcclusion>("AmbientOcclusion");
    remote->register_component<hierro::ContactShadows>("ContactShadows");
    remote->register_component<hierro::ScreenSpaceReflections>("ScreenSpaceReflections");
    remote->register_component<hierro::ScreenSpaceGi>("ScreenSpaceGi");
    remote->register_component<hierro::TemporalAntiAliasing>("TemporalAntiAliasing");
    remote->register_component<hierro::Bloom>("Bloom");
    remote->register_method(
      "render/set_quality",
      [](hierro::World& world, const hierro::IpcJson& params)
        -> hierro::StatusOr<hierro::IpcJson> {
        const auto* preset_value = hierro::ipc_json::member(params, "preset");
        if (!preset_value || !preset_value->is_string()) {
          return hierro::InvalidArgument("render/set_quality requires a string preset");
        }
        const auto preset_text = preset_value->get<std::string>();
        const auto parsed = hierro::parse_render_quality(preset_text);
        if (!parsed) {
          return hierro::InvalidArgument("unknown quality preset: " + preset_text);
        }
        hierro::apply_render_quality(world, *parsed);
        hierro::IpcJson result;
        result["ok"] = true;
        result["preset"] = std::string(hierro::render_quality_name(*parsed));
        return result;
      }
    );
  }
#endif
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

void update_hud(hierro::World& world) {
  auto* hud = world.try_resource<Hud>();
  if (!hud)
    return;
  auto* text = world.registry().try_get<hierro::UiText>(hud->fps);
  if (!text)
    return;
  const auto* stats = world.try_resource<hierro::FrameStats>();
  if (!stats || !stats->has_sample) {
    text->text = "FPS ---";
    return;
  }
  char label[32];
  std::snprintf(label, sizeof(label), "FPS %3.0f", stats->fps_avg);
  text->text = label;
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
#ifdef HIERRO_HAS_IPC
    .add_plugin<hierro::RemotePlugin>()
#endif
    .add_system(hierro::Stage::Startup, setup_scene)
    .add_system(hierro::Stage::Update, update_hud)
    .add_system(hierro::Stage::Update, quit_on_escape);
  HIERRO_EXIT_IF_ERROR(app.run());
}
