#include "scene_test_support.hpp"
#include "hierro/scene/picking/picking_plugin.hpp"

namespace {

entt::entity spawn_cube(
  hierro::World& world,
  hierro::MeshHandle mesh,
  glm::vec3 position,
  hierro::RenderLayers layers = hierro::RenderLayers::layer(0)
) {
  return world.spawn(
    hierro::Transform { .position = position },
    hierro::MeshRenderer { mesh, {}, true },
    layers
  );
}

hierro::Status run_screen_ray() {
  hierro::Camera perspective;
  auto projection = perspective.projection(1.f);
  hierro::FrameCamera camera;
  camera.view = glm::lookAt(glm::vec3(0.f, 0.f, 5.f), glm::vec3(0.f), glm::vec3(0.f, 1.f, 0.f));
  camera.proj = projection;
  camera.proj_unjittered = projection;
  camera.view_proj_unjittered = projection * camera.view;
  camera.valid = true;
  const auto ray = hierro::screen_point_to_ray(camera, { 32.f, 32.f }, { 64, 64 });
  test::check(
    glm::length(ray.direction - glm::vec3(0.f, 0.f, -1.f)) < 0.001f,
    "screen_point_to_ray maps the screen center to the camera forward ray"
  );
  return hierro::Ok();
}

hierro::Status run_raycast_scene() {
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 64, 64 }));
  hierro::World world;
  world.insert_resource<hierro::RenderDevice>(hierro::RenderDevice { std::move(renderer) });
  auto* render = world.try_resource<hierro::RenderDevice>();
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("pick_cube", hierro::MeshData::cube()));
  auto& registry = world.registry();
  const auto front = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  const auto back = spawn_cube(world, mesh, { 0.f, 0.f, -2.f });
  hierro::update_world_transforms(registry);

  const hierro::Ray ray { .origin = { 0.f, 0.f, 5.f }, .direction = { 0.f, 0.f, -1.f } };
  auto hit = hierro::raycast_scene(world, ray);
  test::check(hit && hit->entity == front, "raycast_scene picks the nearest cube");
  test::check(
    hit && std::abs(hit->point.z - 0.5f) < 0.001f && hit->normal.z > 0.9f,
    "raycast_scene reports the front-face intersection point and normal"
  );

  registry.get<hierro::MeshRenderer>(front).visible = false;
  const auto inherited_hidden = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  registry.emplace<hierro::InheritedVisibility>(
    inherited_hidden,
    hierro::InheritedVisibility { false }
  );
  const auto disabled = spawn_cube(world, mesh, { 0.f, 0.f, 0.f });
  registry.emplace<hierro::Pickable>(disabled, hierro::Pickable { false });
  const auto wrong_layer =
    spawn_cube(world, mesh, { 0.f, 0.f, 0.f }, hierro::RenderLayers::layer(1));
  (void)wrong_layer;
  hierro::update_world_transforms(registry);
  hit = hierro::raycast_scene(world, ray, hierro::RenderLayers::layer(0));
  test::check(
    hit && hit->entity == back,
    "raycast_scene skips hidden, disabled and nonmatching-layer entities"
  );
  test::check(
    std::abs(hit->distance - 6.5f) < 0.001f,
    "raycast_scene reports the nearest accepted mesh distance"
  );
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run_screen_ray());
  EXIT_IF_ERROR(run_raycast_scene());
  return test::report();
}
