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
  ASSIGN_OR_RETURN(auto mesh, resources.add_mesh("triangle", hierro::MeshData::triangle()));
  const auto root = world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.95f, 0.35f, 0.25f, 1.f), true },
    Spin { 0.6f }
  );
  world.spawn(
    hierro::Transform { .position = { 1.6f, 0.f, 0.f }, .scale = { 0.35f, 0.35f, 0.35f } },
    hierro::Parent { root },
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.35f, 0.85f, 0.95f, 1.f), true },
    Spin { 1.8f }
  );
  const auto camera_transform =
    hierro::Transform::looking_at({ 0.f, 0.f, 4.f }, { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f });
  world.spawn(camera_transform, hierro::Camera {}, hierro::FlyCamera {});
  world.spawn(hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 1.f });
  return hierro::Ok();
}

hierro::Status animate_scene(hierro::World& world) {
  const auto& time = world.resource<hierro::Time>();
  world.each<hierro::Transform, Spin>([&](hierro::Transform& transform, Spin& spin) {
    transform.rotation =
      glm::angleAxis(float(time.elapsed_seconds) * spin.speed, glm::vec3(0.f, 0.f, 1.f));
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
