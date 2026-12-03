#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <hierro/hierro.hpp>
#include <hierro/scene/scene_all.hpp>
#include <chrono>
#include <memory>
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

} // namespace

struct Application {
  hierro::Status run() {
    ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::windowed()));
    ASSIGN_OR_RETURN(this->app, hierro::Application::init(std::move(canvas)));
    hierro::Renderer& renderer = this->app->renderer();
    hierro::RenderGraph& graph = this->app->graph();

    ASSIGN_OR_RETURN(auto mesh, renderer.resources().add_mesh_handle("triangle", make_triangle()));

    hierro::Scene scene;
    const auto root = scene.create_entity("root");
    scene.registry().emplace<hierro::MeshRenderer>(
      root,
      hierro::MeshRenderer { mesh, {}, glm::vec4(0.95f, 0.35f, 0.25f, 1.f), true }
    );

    const auto child = scene.create_entity("child");
    auto& child_transform = scene.registry().get<hierro::Transform>(child);
    child_transform.position = { 1.6f, 0.f, 0.f };
    child_transform.scale = { 0.35f, 0.35f, 0.35f };
    scene.registry().emplace<hierro::Parent>(child, hierro::Parent { root });
    scene.registry().emplace<hierro::MeshRenderer>(
      child,
      hierro::MeshRenderer { mesh, {}, glm::vec4(0.35f, 0.85f, 0.95f, 1.f), true }
    );

    const auto camera = scene.create_entity("camera");
    scene.registry().emplace<hierro::Camera>(camera);
    scene.registry().get<hierro::Transform>(camera).position = { 0.f, 0.f, 4.f };

    const auto light = scene.create_entity("light");
    scene.registry().emplace<hierro::DirectionalLight>(
      light,
      hierro::DirectionalLight { { 0.f, 0.f, -1.f }, glm::vec3(1.f), 1.f }
    );

    auto color = graph.add_color_target(hierro::Format::eUndefined);
    auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);
    auto& pass = graph.add_pass("scene")
                   .write(color, depth)
                   .write_swapchain()
                   .clear_color(0.04f, 0.05f, 0.08f, 1.f)
                   .clear_depth(1.f);
    RETURN_IF_ERROR(pass.attach_pipeline("shaders/scene.spv"));

    hierro::FrameSceneData frame_data;
    pass.on_execute([&frame_data](hierro::RenderContext& ctx) -> hierro::Status {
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

    static auto start = std::chrono::high_resolution_clock::now();
    while (this->app->poll()) {
      const float elapsed =
        std::chrono::duration<float>(std::chrono::high_resolution_clock::now() - start).count();
      scene.registry().get<hierro::Transform>(root).rotation =
        glm::angleAxis(elapsed * 0.6f, glm::vec3(0.f, 0.f, 1.f));
      scene.registry().get<hierro::Transform>(child).rotation =
        glm::angleAxis(elapsed * 1.8f, glm::vec3(0.f, 0.f, 1.f));

      const auto extent = renderer.get_extent();
      const float aspect = extent.height > 0 ? float(extent.width) / float(extent.height) : 1.f;
      auto extracted = hierro::extract_scene(scene, renderer.resources(), aspect);
      if (!extracted) {
        return std::unexpected(extracted.error());
      }
      frame_data = std::move(*extracted);
      RETURN_IF_ERROR(this->app->render_frame());
    }
    return hierro::Ok();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
