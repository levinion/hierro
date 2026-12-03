#include <hierro/hierro.hpp>
#include <cstdint>
#include <glm/glm.hpp>
#include "save_exr.hpp"

// Headless forward: single frame of viking_room to out.exr.
// Compare ../forward/main.cpp.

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

struct OffscreenState {
  hierro::ImageId color = hierro::INVALID_IMAGE_ID;
};

hierro::Status setup_offscreen(hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("offscreen example requires RenderPlugin");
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
    return hierro::Internal("offscreen example assets failed to resolve");
  }

  auto viking = graph.add_texture("viking", *texture);
  // Must stay single-sampled for readback().
  auto color = graph.add_color_target();
  auto depth = graph.add_depth_target();

  auto& pass = graph.add_pass("main")
                 .read(viking)
                 .write(color, depth)
                 .clear_color(0.f, 0.f, 0.f, 1.f)
                 .clear_depth(1.f);
  RETURN_IF_ERROR(pass.attach_pipeline("shaders/shader.spv"));

  const auto mesh_address = mesh->address();
  pass.on_execute([mesh_address, viking](hierro::RenderContext& ctx) -> hierro::Status {
    UBO ubo {};
    ubo.model = glm::rotate(glm::mat4(1), glm::radians(30.f), glm::vec3(0, 0, 1));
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

  world.insert_resource<OffscreenState>(OffscreenState { color });
  return hierro::Ok();
}

int main() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>(hierro::CanvasSpec::offscreen(800, 600))
    .add_system(hierro::Stage::Startup, setup_offscreen);
  EXIT_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    EXIT_IF_ERROR(hierro::Internal("offscreen example has no RenderDevice"));
  }
  const auto& state = app.world().resource<OffscreenState>();
  auto snapshot = render->get_renderer().snapshot(state.color);
  if (!snapshot) {
    EXIT_IF_ERROR(std::unexpected(snapshot.error()));
  }
  EXIT_IF_ERROR(save_exr("out.exr", *snapshot));
  return 0;
}
