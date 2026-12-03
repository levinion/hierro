#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <hierro/hierro.hpp>
#include <cstdint>

struct UBO {
  alignas(16) glm::mat4 model, view, proj;
};

struct alignas(16) PushGBuffer {
  hierro::GpuAddress verts;
  hierro::GpuAddress indices;
  hierro::GpuAddress ubo;
  uint32_t tex;
  uint32_t samp;
};

struct alignas(16) PushLight {
  uint32_t albedo_tex;
  uint32_t samp;
};

hierro::Status setup_deferred(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("deferred example requires RenderPlugin");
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
    return hierro::Internal("deferred example assets failed to resolve");
  }

  auto viking = graph.add_texture("viking", *texture);
  auto albedo = graph.add_color_target(hierro::Format::eB8G8R8A8Unorm);
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);

  auto& gpass = graph.add_pass("gbuffer")
                  .read(viking)
                  .write(albedo, depth)
                  .clear_color(0.f, 0.f, 0.f, 1.f)
                  .clear_depth(1.f);
  auto& lpass =
    graph.add_pass("lighting").read(albedo).write_swapchain().clear_color(0.1f, 0.1f, 0.2f, 1.f);
  RETURN_IF_ERROR(gpass.attach_pipeline("shaders/gbuffer.spv"));
  RETURN_IF_ERROR(lpass.attach_pipeline("shaders/lighting.spv"));

  const auto mesh_address = mesh->address();
  const auto* world_ptr = &world;
  gpass.on_execute([world_ptr, mesh_address, viking](hierro::RenderContext& ctx) -> hierro::Status {
    const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
    UBO ubo {
      .model = glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1)),
      .view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1)),
      .proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f),
    };
    ubo.proj[1][1] *= -1;

    ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
    ASSIGN_OR_RETURN(auto img, ctx.sampled(viking));
    ctx.push_data(
      PushGBuffer { .verts = mesh_address.verts,
                    .indices = mesh_address.indices,
                    .ubo = ubo_addr,
                    .tex = img.image,
                    .samp = img.sampler }
    );
    ctx.draw(mesh_address.index_count);
    return hierro::Ok();
  });

  lpass.on_execute([albedo](hierro::RenderContext& ctx) -> hierro::Status {
    ASSIGN_OR_RETURN(auto img, ctx.sampled(albedo));
    ctx.push_data(PushLight { .albedo_tex = img.image, .samp = img.sampler });
    ctx.draw(3);
    return hierro::Ok();
  });
  return hierro::Ok();
}

int main() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::windowed())
    .add_system(hierro::Stage::Startup, setup_deferred);
  EXIT_IF_ERROR(app.run());
}
