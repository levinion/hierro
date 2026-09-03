#include <hierro/hierro.hpp>
#include <spdlog/spdlog.h>
#include <glm/glm.hpp>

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
  absl::Status run() {
    ASSIGN_OR_RETURN(this->app, hierro::Application::init());
    auto* r = app->renderer.get();
    auto* g = r->render_graph.get();

    ASSIGN_OR_RETURN(auto model, hierro::Model::load("models/viking_room.obj"));
    ASSIGN_OR_RETURN(auto mesh, r->create_geometry(model->parse()));
    ASSIGN_OR_RETURN(
      auto tex,
      hierro::Texture::load(r, "textures/viking_room.png")
    );

    auto color = g->add_color_target();
    auto depth = g->add_depth_target();

    auto& pass = g->add_pass("main")
                   .write(color, depth, hierro::SWAPCHAIN_ID)
                   .clear_color(0.f, 0.f, 0.f, 1.f)
                   .clear_depth(1.f);

    RETURN_IF_ERROR(pass.attach_pipeline("shaders/shader.spv"));

    hierro::MeshAddress ma = mesh.address();
    ASSIGN_OR_RETURN(auto tex_handles, tex->handles());
    auto [tex_handle, samp_handle] = tex_handles;

    pass.on_execute([=](hierro::RenderContext& ctx) -> absl::Status {
      UBO ubo {};
      static auto t0 = std::chrono::high_resolution_clock::now();
      float t = std::chrono::duration<float>(
                  std::chrono::high_resolution_clock::now() - t0
      )
                  .count();
      ubo.model =
        glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1));
      ubo.view =
        glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
      ubo.proj =
        glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f);
      ubo.proj[1][1] *= -1;
      ctx.push_data(
        Push { .verts = ma.verts,
               .indices = ma.indices,
               .ubo = ctx.upload_transient(ubo),
               .tex = tex_handle,
               .samp = samp_handle }
      );
      ctx.draw(ma.index_count);
      return absl::OkStatus();
    });

    RETURN_IF_ERROR(app->run());
    return absl::OkStatus();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
