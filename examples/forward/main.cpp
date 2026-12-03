#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <hierro/hierro.hpp>

struct UBO {
  alignas(16) glm::mat4 model;
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
};

struct alignas(16) Push {
  hierro::GpuAddress verts;
  hierro::GpuAddress indices;
  hierro::GpuAddress ubo;
  uint32_t tex;
  uint32_t samp;
};

hierro::Status setup_forward(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("forward example requires RenderPlugin");
  }
  auto& renderer = render->get_renderer();
  auto& graph = render->graph();

  ASSIGN_OR_RETURN(
    auto mesh_handle,
    renderer.resources().load_mesh("viking", "models/viking_room.obj")
  );
  ASSIGN_OR_RETURN(
    auto texture_handle,
    renderer.resources().load_texture("viking", "textures/viking_room.png")
  );
  auto* mesh = renderer.resources().get(mesh_handle);
  auto* texture = renderer.resources().get(texture_handle);
  if (!mesh || !texture) {
    return hierro::Internal("forward example assets failed to resolve");
  }

  auto viking = graph.add_texture("viking", *texture);
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);
  auto& pass = graph.add_pass("main")
                 .read(viking)
                 .write(depth)
                 .write_swapchain()
                 .clear_color(0.f, 0.f, 0.f, 1.f)
                 .clear_depth(1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/shader.spv"));

  const auto mesh_address = mesh->address();
  const auto* world_ptr = &world;
  pass.on_execute([world_ptr, mesh_address, viking](hierro::RenderContext& ctx) -> hierro::Status {
    const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
    UBO ubo {};
    ubo.model = glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1));
    ubo.view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
    ubo.proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f);
    ubo.proj[1][1] *= -1;
    ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
    ASSIGN_OR_RETURN(auto img, ctx.sampled(viking));
    ctx.push_data(
      Push { .verts = mesh_address.verts,
             .indices = mesh_address.indices,
             .ubo = ubo_addr,
             .tex = img.image,
             .samp = img.sampler }
    );
    ctx.draw(mesh_address.index_count);
    return hierro::Ok();
  });
  return hierro::Ok();
}

int main() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::windowed())
    .add_system(hierro::Stage::Startup, setup_forward);
  EXIT_IF_ERROR(app.run());
}
