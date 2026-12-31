#pragma once

#include "hierro/core.hpp"
#include "hierro/hierro.hpp"
#include "hierro/scene.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <glm/glm.hpp>
#include <iterator>
#include <string>
#include <glm/gtc/matrix_transform.hpp>
#include <utility>
#include <vector>

#include "check.hpp"

namespace {

struct alignas(16) SceneUbo {
  glm::mat4 model { 1.f };
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
};

struct ScenePush {
  hierro::GpuAddress verts = 0;
  hierro::GpuAddress indices = 0;
  hierro::GpuAddress ubo = 0;
  alignas(16) glm::vec4 base_color { 1.f };
};

[[maybe_unused]] hierro::StatusOr<hierro::Handle<hierro::MeshAsset>> make_mesh_asset(
  hierro::World& world,
  hierro::ResourceManager& resources,
  std::string_view name,
  hierro::MeshData data
) {
  HIERRO_ASSIGN_OR_RETURN(auto handle, resources.add_mesh(name, std::move(data)));
  return hierro::register_mesh_asset(world, handle);
}

[[maybe_unused]] hierro::MeshData make_triangle() {
  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-0.25f, -0.25f, 0.f), glm::vec3(1.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(0.25f, -0.25f, 0.f), glm::vec3(1.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(0.f, 0.25f, 0.f), glm::vec3(1.f), glm::vec2(0.5f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  return mesh;
}

[[maybe_unused]] hierro::ImageId add_test_color_target(hierro::App& app) {
  const hierro::ImageId target { 1 };
  app.add_system(hierro::Stage::Startup, [](hierro::World& world) -> hierro::Status {
    auto* render = world.try_resource<hierro::RenderDevice>();
    if (!render) {
      return hierro::FailedPrecondition("test target requires RenderPlugin");
    }
    (void)render->graph().add_color_target(hierro::Format::eR8G8B8A8Unorm);
    return hierro::Ok();
  });
  return target;
}

[[maybe_unused]] void add_scene_render_plugins(
  hierro::App& app,
  hierro::ImageId target,
  bool shadows = false,
  bool skybox = false,
  uint32_t shadow_resolution = 2048,
  uint32_t shadow_cascades = 1
) {
  app.add_plugin<hierro::ScenePlugin>();
  app.add_plugin<hierro::TransformPlugin>();
  if (shadows) {
    hierro::CascadedShadowConfig shadow_config;
    shadow_config.resolution = shadow_resolution;
    shadow_config.cascade_count = shadow_cascades;
    app.add_plugin<hierro::CascadedShadowPlugin>(shadow_config);
  }
  hierro::ForwardPbrConfig forward_config;
  forward_config.target = target;
  app.add_plugin<hierro::ForwardPbrPlugin>(forward_config);
  if (skybox) {
    app.add_plugin<hierro::SkyboxPlugin>();
  }
}

[[maybe_unused]] bool near(float a, float b) {
  return std::abs(a - b) < 0.0001f;
}

[[maybe_unused]] bool matrix_near(const glm::mat4& a, const glm::mat4& b) {
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      if (!near(a[column][row], b[column][row])) {
        return false;
      }
    }
  }
  return true;
}

struct IntegrationState {
  hierro::ImageId color = hierro::ImageId{};
};

[[maybe_unused]] hierro::Status setup_plugin_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("plugin integration requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto mesh, hierro::add_mesh(world, make_triangle(), "triangle"));

  auto& registry = world.registry();
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial red;
  red.base_color = { 1.f, 0.f, 0.f, 1.f };
  hierro::StandardMaterial green;
  green.base_color = { 0.f, 1.f, 0.f, 1.f };
  const auto red_material = materials.add(red);
  const auto green_material = materials.add(green);
  const auto camera = world.spawn();
  registry.emplace<hierro::Transform>(camera);
  registry.emplace_or_replace<hierro::GlobalTransform>(camera);
  registry.get<hierro::Transform>(camera).position = { 0.f, 0.f, 2.f };
  registry.emplace<hierro::Camera>(camera);

  for (float x : { -0.35f, 0.35f }) {
    const auto entity = world.spawn();
    registry.emplace<hierro::Transform>(entity);
    registry.emplace_or_replace<hierro::GlobalTransform>(entity);
    registry.get<hierro::Transform>(entity).position = { x, 0.f, 0.f };
    registry.emplace<hierro::MeshRenderer>(
      entity,
      hierro::MeshRenderer { mesh, x < 0.f ? red_material : green_material, true }
    );
  }

  auto& graph = render->graph();
  auto color = graph.add_color_target(hierro::Format::eR8G8B8A8Unorm);
  auto& pass = graph.add_pass("plugin_scene").write(color).clear_color(0.f, 0.f, 0.f, 1.f);
  HIERRO_RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene_mesh.spv"));
  const auto* world_ptr = &world;
  pass.on_execute([world_ptr](hierro::RenderContext& ctx) -> hierro::Status {
    const auto& camera = world_ptr->resource<hierro::FrameCamera>();
    const auto& draws = world_ptr->resource<hierro::FrameDraws>();
    for (const auto& draw : draws.items) {
      SceneUbo ubo { draw.model, camera.view, camera.proj };
      HIERRO_ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(ScenePush { draw.mesh.verts, draw.mesh.indices, ubo_address, draw.base_color });
      ctx.draw(draw.mesh.index_count);
    }
    return hierro::Ok();
  });
  world.insert_resource<IntegrationState>(IntegrationState { color });
  return hierro::Ok();
}

struct MeshPluginState {
  entt::entity entity = entt::null;
};

[[maybe_unused]] hierro::Status setup_mesh_plugin_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("mesh plugin test requires RenderPlugin");
  }
  HIERRO_ASSIGN_OR_RETURN(auto mesh, hierro::add_mesh(world, make_triangle(), "triangle"));
  auto& materials = world.ensure_resource<hierro::Assets<hierro::StandardMaterial>>();
  hierro::StandardMaterial red;
  red.base_color = { 1.f, 0.f, 0.f, 1.f };
  hierro::StandardMaterial green;
  green.base_color = { 0.f, 1.f, 0.f, 1.f };
  const auto red_material = materials.add(red);
  const auto green_material = materials.add(green);

  world.spawn(
    hierro::Transform { .position = { 0.f, 0.f, 2.f } },
    hierro::Camera {},
    hierro::ScreenSpaceReflections {},
    hierro::ScreenSpaceGi {}
  );

  entt::entity first = entt::null;
  for (float x : { -0.35f, 0.35f }) {
    const auto entity = world.spawn(
      hierro::Transform { .position = { x, 0.f, 0.f } },
      hierro::MeshRenderer { mesh, x < 0.f ? red_material : green_material, true }
    );
    if (first == entt::null) {
      first = entity;
    }
  }
  world.spawn(hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 3.f });
  world.insert_resource<MeshPluginState>(MeshPluginState { first });
  return hierro::Ok();
}

[[maybe_unused]] entt::entity create_entity(hierro::World& world, std::string_view name = "") {
  const auto entity = world.spawn();
  auto& registry = world.registry();
  registry.emplace<hierro::Transform>(entity);
  registry.emplace_or_replace<hierro::GlobalTransform>(entity);
  if (!name.empty()) {
    registry.emplace<hierro::Name>(entity, std::string(name));
  }
  return entity;
}

} // namespace
