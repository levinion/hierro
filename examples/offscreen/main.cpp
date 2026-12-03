#include <hierro/hierro.hpp>
#include <cstdint>
#include <glm/glm.hpp>
#include <memory>
#include <utility>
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

struct Application {
  hierro::Status run() {
    ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(800, 600)));
    ASSIGN_OR_RETURN(this->app, hierro::Application::init(std::move(canvas)));
    hierro::Renderer& r = app->renderer();
    hierro::RenderGraph& g = app->graph();

    ASSIGN_OR_RETURN(auto mesh_handle, r.resources().load_mesh("viking", "models/viking_room.obj"));
    ASSIGN_OR_RETURN(
      auto texture_handle,
      r.resources().load_texture("viking", "textures/viking_room.png")
    );
    auto* mesh = r.resources().get(mesh_handle);
    auto* tex = r.resources().get(texture_handle);
    if (!mesh || !tex) {
      return hierro::Internal("example asset failed to resolve");
    }

    auto viking = g.add_texture("viking", *tex);
    // Must stay single-sampled for readback().
    auto color = g.add_color_target();
    auto depth = g.add_depth_target();

    auto& pass = g.add_pass("main")
                   .read(viking)
                   .write(color, depth)
                   .clear_color(0.f, 0.f, 0.f, 1.f)
                   .clear_depth(1.f);
    RETURN_IF_ERROR(pass.attach_pipeline("shaders/shader.spv"));

    hierro::MeshAddress ma = mesh->address();

    pass.on_execute([ma, viking](hierro::RenderContext& ctx) -> hierro::Status {
      UBO ubo {};
      ubo.model = glm::rotate(glm::mat4(1), glm::radians(30.f), glm::vec3(0, 0, 1));
      ubo.view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
      ubo.proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f);
      ubo.proj[1][1] *= -1;
      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto img, ctx.sampled(viking));
      ctx.push_data(
        Push { .verts = ma.verts,
               .indices = ma.indices,
               .ubo = ubo_addr,
               .tex = img.image,
               .samp = img.sampler }
      );
      ctx.draw(ma.index_count);
      return hierro::Ok();
    });

    RETURN_IF_ERROR(app->render_frame());
    ASSIGN_OR_RETURN(auto snap, r.snapshot(color));
    RETURN_IF_ERROR(save_exr("out.exr", snap));
    return hierro::Ok();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
