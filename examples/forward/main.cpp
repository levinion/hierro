#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>

namespace {
struct Spin {
  float degrees_per_second = 90.f;
};

hierro::Status setup_scene(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& resources = render->resources();
  ASSIGN_OR_RETURN(auto mesh, resources.load_mesh("viking", "models/viking_room.obj"));
  ASSIGN_OR_RETURN(auto texture, resources.load_texture("viking", "textures/viking_room.png"));
  ASSIGN_OR_RETURN(auto image, render->graph().add_texture("viking", texture));
  (void)image;
  world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { mesh, texture, glm::vec4(1.f), true },
    Spin {}
  );
  world.spawn(
    hierro::Transform::looking_at({ 2.f, 2.f, 2.f }, { 0.f, 0.f, 0.f }, { 0.f, 0.f, 1.f }),
    hierro::Camera {}
  );
  world.spawn(hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 1.f });
  return hierro::Ok();
}

hierro::Status animate_scene(hierro::World& world) {
  const auto& time = world.resource<hierro::Time>();
  world.each<hierro::Transform, Spin>([&](hierro::Transform& transform, Spin& spin) {
    transform.rotation = glm::angleAxis(
      float(time.elapsed_seconds) * glm::radians(spin.degrees_per_second),
      glm::vec3(0.f, 0.f, 1.f)
    );
  });
  return hierro::Ok();
}
} // namespace

int main() {
  hierro::App app;
  app.add_plugin<hierro::DefaultPlugins>(hierro::CanvasSpec::windowed())
    .add_system(hierro::Stage::Startup, setup_scene)
    .add_system(hierro::Stage::Update, animate_scene);
  EXIT_IF_ERROR(app.run());
}
