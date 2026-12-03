#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <hierro/core.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene.hpp>
#include <utility>

namespace {

struct alignas(16) SceneUbo {
  glm::mat4 model { 1.f };
  glm::mat4 view { 1.f };
  glm::mat4 proj { 1.f };
  glm::vec4 light_dir { 0.f, 0.f, 1.f, 0.f };
  glm::vec4 light_color { 1.f };
};

struct Push {
  hierro::GpuAddress verts = 0;
  hierro::GpuAddress indices = 0;
  hierro::GpuAddress ubo = 0;
  alignas(16) glm::vec4 base_color { 1.f };
};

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

glm::vec4 light_direction(const hierro::FrameSceneData& data) {
  const glm::vec3 direction = glm::length(data.light_dir) > 0.0001f ? glm::normalize(data.light_dir)
                                                                    : glm::vec3(0.f, 0.f, -1.f);
  return glm::vec4(direction, 0.f);
}

hierro::Status setup_scene(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("scene example requires RenderPlugin");
  }
  ASSIGN_OR_RETURN(auto mesh, render->resources().add_mesh("triangle", make_triangle()));

  auto& registry = world.registry();
  const auto root = world.spawn();
  registry.emplace<hierro::Transform>(root);
  registry.emplace<hierro::WorldTransform>(root);
  registry.emplace<hierro::MeshRenderer>(
    root,
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.95f, 0.35f, 0.25f, 1.f), true }
  );

  const auto child = world.spawn();
  registry.emplace<hierro::Transform>(child);
  registry.emplace<hierro::WorldTransform>(child);
  auto& child_transform = registry.get<hierro::Transform>(child);
  child_transform.position = { 1.6f, 0.f, 0.f };
  child_transform.scale = { 0.35f, 0.35f, 0.35f };
  registry.emplace<hierro::Parent>(child, hierro::Parent { root });
  registry.emplace<hierro::MeshRenderer>(
    child,
    hierro::MeshRenderer { mesh, {}, glm::vec4(0.35f, 0.85f, 0.95f, 1.f), true }
  );

  const auto camera = world.spawn();
  registry.emplace<hierro::Transform>(camera);
  registry.emplace<hierro::WorldTransform>(camera);
  registry.get<hierro::Transform>(camera).position = { 0.f, 0.f, 4.f };
  registry.emplace<hierro::Camera>(camera);

  const auto light = world.spawn();
  registry.emplace<hierro::DirectionalLight>(
    light,
    hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 1.f }
  );

  auto& graph = render->graph();
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);
  auto& pass = graph.add_pass("scene")
                 .write(depth)
                 .write_swapchain()
                 .clear_color(0.04f, 0.05f, 0.08f, 1.f)
                 .clear_depth(1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene.spv"));

  const auto* world_ptr = &world;
  pass.on_execute([world_ptr](hierro::RenderContext& ctx) -> hierro::Status {
    const auto& frame_data = world_ptr->resource<hierro::FrameSceneData>();
    for (const auto& draw : frame_data.draws) {
      SceneUbo ubo {
        draw.model,
        frame_data.view,
        frame_data.proj,
        light_direction(frame_data),
        glm::vec4(frame_data.light_color * frame_data.light_intensity, 0.f),
      };
      ASSIGN_OR_RETURN(auto ubo_address, ctx.upload_transient(ubo));
      ctx.push_data(Push { draw.mesh.verts, draw.mesh.indices, ubo_address, draw.base_color });
      ctx.draw(draw.mesh.index_count);
    }
    return hierro::Ok();
  });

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
  app.add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::windowed())
    .add_plugin<hierro::ScenePlugin>()
    .add_system(hierro::Stage::Startup, setup_scene)
    .add_system(hierro::Stage::Update, animate_scene);
  EXIT_IF_ERROR(app.run());
}
