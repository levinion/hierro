#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>
#include <hierro/default_plugins.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <hierro/ui/ui_components.hpp>

namespace {

struct ShowcaseState {
  entt::entity fps = entt::null;
  entt::entity tinted_fox = entt::null;
  bool fox_tinted = false;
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

void tint_subtree(entt::registry& registry, entt::entity root, const hierro::MaterialTint& tint) {
  if (!registry.valid(root)) {
    return;
  }
  if (registry.all_of<hierro::MeshRenderer>(root)) {
    registry.emplace_or_replace<hierro::MaterialTint>(root, tint);
  }
  if (const auto* children = registry.try_get<hierro::Children>(root); children) {
    for (const auto child : children->entities) {
      tint_subtree(registry, child, tint);
    }
  }
}

hierro::Status setup_showcase(
  hierro::World& world,
  const std::filesystem::path& scene_path,
  const std::filesystem::path& fox_path,
  const std::filesystem::path& texture_path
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
  world.ensure_resource<hierro::Environment>().ibl_intensity = 0.35f;
  world.spawn(hierro::DirectionalLight {});

  const auto counter_texture = texture_path.empty()
    ? hierro::Handle<hierro::TextureAsset> {}
    : assets.load<hierro::TextureAsset>(world, texture_path);
  hierro::StandardMaterial counter_material =
    hierro::StandardMaterial::pbr({ 0.045f, 0.038f, 0.032f, 1.f }, 0.15f, 0.06f);
  counter_material.albedo_texture = counter_texture;
  const auto marble = hierro::add_material(world, counter_material);
  const auto chrome =
    hierro::add_material(world, hierro::StandardMaterial::metal({ 0.92f, 0.89f, 0.84f, 1.f }, 0.08f));

  ASSIGN_OR_RETURN(auto platform, hierro::add_mesh(world, hierro::MeshData::cube()));
  ASSIGN_OR_RETURN(auto sphere, hierro::add_mesh(world, hierro::MeshData::sphere()));
  hierro::spawn_mesh(
    world,
    hierro::Transform::from_xyz(-4.f, 0.02f, 0.f).with_scale({ 6.f, 0.04f, 3.f }),
    platform,
    marble
  );
  hierro::spawn_mesh(
    world,
    hierro::Transform::from_xyz(-4.f, 0.69f, 0.f).with_scale(0.65f),
    sphere,
    chrome
  );
  const auto sponza = assets.load<hierro::GltfAsset>(world, scene_path);
  world.spawn(hierro::Transform {}, hierro::SceneRoot { sponza });

  auto& state = world.ensure_resource<ShowcaseState>();
  state.fps = world.spawn(
    hierro::UiNode::anchored(hierro::UiAnchor::TopRight, { 20.f, 18.f })
      .row()
      .center()
      .pad(hierro::UiEdges::symmetric(14.f, 10.f)),
    hierro::UiStyle::glass_pill(16.f),
    hierro::UiText { "FPS ---" },
    hierro::UiInteraction {}
  );
  if (!fox_path.empty()) {
    // Khronos Fox is authored in centimetres; scale it onto the marble table.
    const auto fox = assets.load<hierro::GltfAsset>(world, fox_path);
    world.spawn(
      hierro::Transform::from_xyz(-2.1f, 0.04f, 0.75f)
        .with_rotation(glm::angleAxis(glm::radians(35.f), glm::vec3(0.f, 1.f, 0.f)))
        .with_scale(0.011f),
      hierro::SceneRoot { fox }
    );
    state.tinted_fox = world.spawn(
      hierro::Transform::from_xyz(-3.1f, 0.04f, -0.55f)
        .with_rotation(glm::angleAxis(glm::radians(-125.f), glm::vec3(0.f, 1.f, 0.f)))
        .with_scale(0.011f),
      hierro::SceneRoot { fox },
      hierro::MaterialTint {
        .color_tint = { 1.05f, 0.92f, 0.78f, 1.f },
        .emissive_add = { 0.035f, 0.022f, 0.008f, 0.f },
      }
    );
  }

  // Restrained warm dust above the courtyard; additive particles bloom softly.
  world.spawn(
    hierro::Transform::from_xyz(-5.f, 2.8f, 0.f),
    hierro::Particle3dEmitter {
      .active = true,
      .emit_rate = 9.f,
      .max_particles = 96,
      .lifetime_min = 4.f,
      .lifetime_max = 8.f,
      .speed_min = 0.05f,
      .speed_max = 0.18f,
      .direction = { 0.f, 1.f, 0.f },
      .spread_rad = 1.2f,
      .size = 0.025f,
      .stretch = 0.f,
      .color_start = { 1.f, 0.72f, 0.36f, 0.5f },
      .shape = hierro::Particle3dShape::SoftCircle,
      .gravity = { 0.f, 0.012f, 0.f },
      .drag = 0.15f,
      .additive = true,
    }
  );
  return hierro::Ok();
}

void update_showcase(hierro::World& world) {
  auto* state = world.try_resource<ShowcaseState>();
  auto* time = world.try_resource<hierro::Time>();
  if (!state || !time) {
    return;
  }
  auto& registry = world.registry();
  if (auto* text = registry.try_get<hierro::UiText>(state->fps); text) {
    const float fps = time->delta_seconds > 0.00001f ? 1.f / time->delta_seconds : 0.f;
    char label[32];
    std::snprintf(label, sizeof(label), "FPS %3.0f", fps);
    text->text = label;
  }
  if (!state->fox_tinted && state->tinted_fox != entt::null) {
    const auto* root = registry.try_get<hierro::SceneRoot>(state->tinted_fox);
    if (root && root->state == hierro::SceneRootState::Ready) {
      tint_subtree(
        registry,
        root->instance_root,
        hierro::MaterialTint {
          .color_tint = { 1.05f, 0.92f, 0.78f, 1.f },
          .emissive_add = { 0.035f, 0.022f, 0.008f, 0.f },
        }
      );
      state->fox_tinted = true;
    }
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
  const auto texture_path = scene_path.parent_path() / "white.png";

  hierro::PbrConfig pbr;
  pbr.renderer = hierro::MainRendererMode::Deferred;
  pbr.occlusion = hierro::OcclusionCullingMode::HiZ;
  auto plugins = hierro::DefaultPlugins {}.set<hierro::PbrPlugin>(pbr);

  hierro::App app;
  app.add_plugins(std::move(plugins))
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(
      hierro::Stage::Startup,
      [scene_path, fox_path, texture_path](hierro::World& world) -> hierro::Status {
        RETURN_IF_ERROR(setup_showcase(world, scene_path, fox_path, texture_path));
        return hierro::Ok();
      }
    )
    .add_system(hierro::Stage::Update, [](hierro::World& world) { update_showcase(world); });
  EXIT_IF_ERROR(app.run());
}
