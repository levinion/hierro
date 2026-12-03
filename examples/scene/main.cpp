#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>

namespace {

struct SceneState {
  entt::entity root = entt::null;
  entt::entity child = entt::null;
};

hierro::MeshData make_triangle() {
  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-0.7f, -0.7f, 0.f), glm::vec3(1.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(0.7f, -0.7f, 0.f), glm::vec3(1.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(0.f, 0.7f, 0.f), glm::vec3(1.f), glm::vec2(0.5f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  return mesh;
}

hierro::Status setup_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("scene example requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("triangle", make_triangle()));

  const auto root = world.spawn(
    hierro::Transform {},
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.95f, 0.35f, 0.25f, 1.f), true }
  );
  const auto child = world.spawn(
    hierro::Transform { .position = { 1.6f, 0.f, 0.f }, .scale = { 0.35f, 0.35f, 0.35f } },
    hierro::Parent { root },
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.35f, 0.85f, 0.95f, 1.f), true }
  );
  world.spawn(hierro::Transform { .position = { 0.f, 0.f, 4.f } }, hierro::Camera {});
  world.spawn(hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 1.f });

  world.insert_resource<SceneState>(SceneState { root, child });
  return hierro::Ok();
}

hierro::Status animate_scene(hierro::World& world) {
  const auto& time = world.resource<hierro::Time>();
  const auto& state = world.resource<SceneState>();
  auto& registry = world.registry();
  if (!registry.valid(state.root) || !registry.valid(state.child)) {
    return hierro::Ok();
  }
  registry.get<hierro::Transform>(state.root).rotation =
    glm::angleAxis(float(time.elapsed_seconds) * 0.6f, glm::vec3(0.f, 0.f, 1.f));
  registry.get<hierro::Transform>(state.child).rotation =
    glm::angleAxis(float(time.elapsed_seconds) * 1.8f, glm::vec3(0.f, 0.f, 1.f));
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
