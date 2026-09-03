#include <glm/glm.hpp>
#include <hierro/hierro.hpp>
#include <spdlog/spdlog.h>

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

struct Application {
  absl::Status run() {
    ASSIGN_OR_RETURN(app, hierro::Application::init());
    auto* r = app->renderer.get();
    auto* g = r->render_graph.get();

    ASSIGN_OR_RETURN(auto model, hierro::Model::load("models/viking_room.obj"));
    ASSIGN_OR_RETURN(auto mesh, r->create_geometry(model->parse()));
    ASSIGN_OR_RETURN(
      auto tex,
      hierro::Texture::load(r, "textures/viking_room.png")
    );

    constexpr auto no_msaa = hierro::Samples::e1;
    auto albedo = g->add_color_target(hierro::Format::eB8G8R8A8Unorm, no_msaa);
    auto depth = g->add_depth_target(hierro::Format::eD32Sfloat, no_msaa);

    auto& gpass = g->add_pass("gbuffer")
                    .write(albedo, depth)
                    .clear_color(0.f, 0.f, 0.f, 1.f)
                    .clear_depth(1.f);

    auto& lpass = g->add_pass("lighting")
                    .read(albedo)
                    .write(hierro::SWAPCHAIN_ID)
                    .clear_color(0.1f, 0.1f, 0.2f, 1.f);

    RETURN_IF_ERROR(gpass.attach_pipeline("shaders/gbuffer.spv"));
    RETURN_IF_ERROR(lpass.attach_pipeline("shaders/lighting.spv"));

    hierro::MeshAddress mesh_addr = mesh.address();
    ASSIGN_OR_RETURN(auto tex_handles, tex->handles());
    auto [tex_handle, samp_handle] = tex_handles;

    gpass.on_execute([=](hierro::RenderContext& ctx) -> absl::Status {
      static auto t0 = std::chrono::high_resolution_clock::now();
      float t = std::chrono::duration<float>(
                  std::chrono::high_resolution_clock::now() - t0
      )
                  .count();

      UBO ubo {
        .model =
          glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1)),
        .view = glm::lookAt(
          glm::vec3(2, 2, 2),
          glm::vec3(0, 0, 0),
          glm::vec3(0, 0, 1)
        ),
        .proj =
          glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f)
      };
      ubo.proj[1][1] *= -1;

      ctx.push_data(
        PushGBuffer { .verts = mesh_addr.verts,
                      .indices = mesh_addr.indices,
                      .ubo = ctx.upload_transient(ubo),
                      .tex = tex_handle,
                      .samp = samp_handle }
      );

      ctx.draw(mesh_addr.index_count);
      return absl::OkStatus();
    });

    lpass.on_execute([=](hierro::RenderContext& ctx) -> absl::Status {
      uint32_t samp = ctx.renderer->get_sampler_linear_clamp();
      ctx.push_data(
        PushLight { .albedo_tex = ctx.get_texture(albedo),
                    .samp = samp }
      );
      ctx.draw(3);
      return absl::OkStatus();
    });

    return app->run();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
