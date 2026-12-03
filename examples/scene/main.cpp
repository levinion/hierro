#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>

namespace {
struct Spin {
  float speed = 1.f;
};

struct SunState {
  bool paused = false;
};

struct Orbit {
  glm::vec3 center { 0.f };
  float radius = 4.f;
  float speed = 0.5f;
  float phase = 0.f;
};

hierro::Status setup_scene(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& resources = render->resources();
  ASSIGN_OR_RETURN(auto ground, resources.add_mesh("ground", hierro::MeshData::quad()));
  ASSIGN_OR_RETURN(auto sphere, resources.add_mesh("sphere", hierro::MeshData::sphere()));
  ASSIGN_OR_RETURN(auto cube, resources.add_mesh("cube", hierro::MeshData::cube()));
  ASSIGN_OR_RETURN(auto viking_mesh, resources.load_mesh("viking", "models/viking_room.obj"));
  ASSIGN_OR_RETURN(
    auto viking_texture,
    resources.load_texture("viking", "textures/viking_room.png")
  );
  auto& materials = world.resource<hierro::Assets<hierro::StandardMaterial>>();

  hierro::StandardMaterial ground_material;
  ground_material.base_color = { 0.18f, 0.2f, 0.24f, 1.f };
  ground_material.roughness = 0.92f;
  const auto ground_handle = materials.add(ground_material);

  hierro::StandardMaterial viking_material;
  viking_material.base_color = { 1.f, 1.f, 1.f, 1.f };
  viking_material.roughness = 0.55f;
  viking_material.albedo_texture = viking_texture;
  const auto viking_handle = materials.add(viking_material);

  hierro::StandardMaterial metal;
  metal.base_color = { 0.9f, 0.55f, 0.15f, 1.f };
  metal.metallic = 1.f;
  metal.roughness = 0.15f;
  hierro::StandardMaterial child_material;
  child_material.base_color = { 0.3f, 0.75f, 0.95f, 1.f };
  child_material.metallic = 0.65f;
  child_material.roughness = 0.25f;
  const auto metal_handle = materials.add(metal);
  const auto child_handle = materials.add(child_material);

  auto floor = hierro::Transform {};
  floor.position = { 0.f, -1.f, 0.f };
  floor.rotation = glm::angleAxis(glm::radians(-90.f), glm::vec3(1.f, 0.f, 0.f));
  floor.scale = { 20.f, 20.f, 20.f };
  world.spawn(floor, hierro::MeshRenderer { ground, {}, {}, true, ground_handle });

  for (uint32_t y = 0; y < 5; ++y) {
    for (uint32_t x = 0; x < 5; ++x) {
      hierro::StandardMaterial material;
      material.base_color = { 0.95f, 0.95f, 0.95f, 1.f };
      material.roughness = 0.08f + 0.87f * (float(x) / 4.f);
      material.metallic = float(y) / 4.f;
      world.spawn(
        hierro::Transform {
          .position = { -4.2f + 0.9f * float(x), -0.65f, -1.8f + 0.9f * float(y) },
          .scale = { 0.7f, 0.7f, 0.7f },
        },
        hierro::MeshRenderer { sphere, {}, {}, true, materials.add(material) }
      );
    }
  }

  world.spawn(
    hierro::Transform {
      .position = { 3.6f, -1.f, 0.f },
      .rotation = glm::angleAxis(glm::radians(180.f), glm::vec3(0.f, 1.f, 0.f)),
      .scale = { 1.4f, 1.4f, 1.4f },
    },
    hierro::MeshRenderer { viking_mesh, {}, {}, true, viking_handle }
  );

  const auto root = world.spawn(
    hierro::Transform { .position = { 0.f, 1.f, 0.f }, .scale = { 0.45f, 0.45f, 0.45f } },
    hierro::MeshRenderer { cube, {}, {}, true, metal_handle },
    Spin { 0.6f }
  );
  world.spawn(
    hierro::Transform { .position = { 1.3f, 0.f, 0.f }, .scale = { 0.35f, 0.35f, 0.35f } },
    hierro::Parent { root },
    hierro::MeshRenderer { cube, {}, {}, true, child_handle },
    Spin { 1.8f }
  );

  world.spawn(
    hierro::Transform::looking_at({ 0.f, 3.f, 10.f }, { 0.f, 0.6f, 0.f }, { 0.f, 1.f, 0.f }),
    hierro::Camera {},
    hierro::FlyCamera {}
  );
  world.spawn(hierro::DirectionalLight {});
  world.spawn(
    hierro::Transform {},
    hierro::PointLight {
      .color = { 1.f, 0.32f, 0.08f },
      .intensity = 16.f,
      .range = 11.f,
    },
    Orbit { .center = { -2.4f, 1.2f, 0.f }, .radius = 4.2f, .speed = 0.55f, .phase = 0.f }
  );
  world.spawn(
    hierro::Transform {},
    hierro::PointLight {
      .color = { 0.08f, 0.55f, 1.f },
      .intensity = 14.f,
      .range = 11.f,
    },
    Orbit {
      .center = { -2.4f, 1.1f, 0.f },
      .radius = 4.2f,
      .speed = 0.55f,
      .phase = 3.14159265f,
    }
  );
  world.insert_resource<SunState>(SunState {});
  return hierro::Ok();
}

hierro::Status animate_scene(hierro::World& world) {
  const auto& time = world.resource<hierro::Time>();
  if (auto* input = world.try_resource<hierro::Input>(); input) {
    if (input->just_pressed(hierro::Key::Space) || input->just_pressed(hierro::Key::P)) {
      world.resource<SunState>().paused = !world.resource<SunState>().paused;
    }
  }
  if (!world.resource<SunState>().paused) {
    const glm::vec3 base { -0.4f, -1.f, -0.5f };
    const glm::vec3 direction =
      glm::angleAxis(float(time.elapsed_seconds) * 0.35f, glm::vec3(0.f, 1.f, 0.f)) * base;
    world.each<hierro::DirectionalLight>([&](hierro::DirectionalLight& light) {
      light.direction = direction;
    });
  }
  world.each<hierro::Transform, Spin>([&](hierro::Transform& transform, Spin& spin) {
    transform.rotation =
      glm::angleAxis(float(time.elapsed_seconds) * spin.speed, glm::vec3(0.f, 1.f, 0.f));
  });
  world.each<hierro::Transform, Orbit>([&](hierro::Transform& transform, const Orbit& orbit) {
    const float angle = float(time.elapsed_seconds) * orbit.speed + orbit.phase;
    transform.position =
      orbit.center + glm::vec3(std::cos(angle) * orbit.radius, 0.f, std::sin(angle) * orbit.radius);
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
