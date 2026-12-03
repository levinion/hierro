#include <glm/gtc/quaternion.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>

namespace {
struct Spin {
  float speed = 1.f;
};

hierro::Status setup_scene(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& resources = render->resources();
  ASSIGN_OR_RETURN(auto ground, resources.add_mesh("ground", hierro::MeshData::quad()));
  ASSIGN_OR_RETURN(auto cube, resources.add_mesh("cube", hierro::MeshData::cube()));
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();

  hierro::StandardMaterial ground_material;
  ground_material.base_color = { 0.22f, 0.24f, 0.28f, 1.f };
  ground_material.roughness = 0.9f;
  hierro::StandardMaterial metal;
  metal.base_color = { 0.9f, 0.55f, 0.15f, 1.f };
  metal.metallic = 1.f;
  metal.roughness = 0.15f;
  hierro::StandardMaterial child_material;
  child_material.base_color = { 0.3f, 0.75f, 0.95f, 1.f };
  child_material.metallic = 0.65f;
  child_material.roughness = 0.25f;
  const auto ground_handle = materials.add(ground_material);
  const auto metal_handle = materials.add(metal);
  const auto child_handle = materials.add(child_material);

  auto floor = hierro::Transform {};
  floor.position = { 0.f, -1.f, 0.f };
  floor.rotation = glm::angleAxis(glm::radians(-90.f), glm::vec3(1.f, 0.f, 0.f));
  floor.scale = { 12.f, 12.f, 12.f };
  world.spawn(floor, hierro::MeshRenderer { ground, {}, {}, true, ground_handle });

  const auto root = world.spawn(
    hierro::Transform { .position = { 0.f, 0.4f, 0.f } },
    hierro::MeshRenderer { cube, {}, {}, true, metal_handle },
    Spin { 0.6f }
  );
  world.spawn(
    hierro::Transform { .position = { 1.6f, 0.4f, 0.f }, .scale = { 0.35f, 0.35f, 0.35f } },
    hierro::Parent { root },
    hierro::MeshRenderer { cube, {}, {}, true, child_handle },
    Spin { 1.8f }
  );
  world.spawn(
    hierro::Transform::looking_at({ 0.f, 2.5f, 6.f }, { 0.f, 0.2f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::FlyCamera {}
  );
  world.spawn(hierro::DirectionalLight {});
  return hierro::Ok();
}

hierro::Status animate_scene(hierro::World& world) {
  const auto& time = world.resource<hierro::Time>();
  world.each<hierro::Transform, Spin>([&](hierro::Transform& transform, Spin& spin) {
    transform.rotation =
      glm::angleAxis(float(time.elapsed_seconds) * spin.speed, glm::vec3(0.f, 1.f, 0.f));
  });
  return hierro::Ok();
}
} // namespace

int main() {
  hierro::App app;
  app.add_plugin<hierro::DefaultPlugins>(hierro::CanvasSpec::windowed())
    .add_plugin<hierro::FlyCameraPlugin>()
    .add_system(hierro::Stage::Startup, setup_scene)
    .add_system(hierro::Stage::Update, animate_scene);
  EXIT_IF_ERROR(app.run());
}
