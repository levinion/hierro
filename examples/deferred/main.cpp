#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <hierro/hierro.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <utility>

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
  hierro::Status run() {
    ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::windowed()));
    ASSIGN_OR_RETURN(app, hierro::Application::init(std::move(canvas)));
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
    auto albedo = g.add_color_target(hierro::Format::eB8G8R8A8Unorm);
    auto depth = g.add_depth_target(hierro::Format::eD32Sfloat);

    auto& gpass = g.add_pass("gbuffer")
                    .read(viking)
                    .write(albedo, depth)
                    .clear_color(0.f, 0.f, 0.f, 1.f)
                    .clear_depth(1.f);

    auto& lpass =
      g.add_pass("lighting").read(albedo).write_swapchain().clear_color(0.1f, 0.1f, 0.2f, 1.f);

    RETURN_IF_ERROR(gpass.attach_pipeline("shaders/gbuffer.spv"));
    RETURN_IF_ERROR(lpass.attach_pipeline("shaders/lighting.spv"));

    hierro::MeshAddress mesh_addr = mesh->address();

    gpass.on_execute([mesh_addr, viking](hierro::RenderContext& ctx) -> hierro::Status {
      static auto t0 = std::chrono::high_resolution_clock::now();
      float t =
        std::chrono::duration<float>(std::chrono::high_resolution_clock::now() - t0).count();

      UBO ubo { .model = glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1)),
                .view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1)),
                .proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f) };
      ubo.proj[1][1] *= -1;

      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto img, ctx.sampled(viking));
      ctx.push_data(
        PushGBuffer { .verts = mesh_addr.verts,
                      .indices = mesh_addr.indices,
                      .ubo = ubo_addr,
                      .tex = img.image,
                      .samp = img.sampler }
      );

      ctx.draw(mesh_addr.index_count);
      return hierro::Ok();
    });

    lpass.on_execute([albedo](hierro::RenderContext& ctx) -> hierro::Status {
      ASSIGN_OR_RETURN(auto img, ctx.sampled(albedo));
      ctx.push_data(PushLight { .albedo_tex = img.image, .samp = img.sampler });
      ctx.draw(3);
      return hierro::Ok();
    });

    while (app->poll()) {
      RETURN_IF_ERROR(app->render_frame());
    }
    return hierro::Ok();
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
