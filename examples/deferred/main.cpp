#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <hierro/hierro.hpp>
#include <array>
#include <cmath>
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

struct PointLight {
  alignas(16) glm::vec4 position;
  alignas(16) glm::vec4 color;
};

struct alignas(16) LightUbo {
  std::array<PointLight, 8> lights;
  alignas(16) glm::vec4 camera_pos;
};

struct alignas(16) PushLight {
  uint32_t albedo_tex;
  uint32_t normal_tex;
  uint32_t pos_tex;
  uint32_t samp;
  hierro::GpuAddress ubo;
};

hierro::Status setup_deferred(hierro::World& world) {
  ASSIGN_OR_RETURN(auto* render, world.require_resource<hierro::RenderDevice>());
  auto& renderer = render->get_renderer();
  auto& graph = render->graph();
  auto& resources = renderer.resources();

  ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh("sphere", hierro::MeshData::sphere()));
  ASSIGN_OR_RETURN(auto texture_handle, resources.load_texture("texture", "textures/texture.jpg"));
  ASSIGN_OR_RETURN(auto mesh_address, resources.mesh_address(mesh_handle));
  ASSIGN_OR_RETURN(auto texture, graph.add_texture("texture", texture_handle));
  auto albedo = graph.add_color_target(hierro::Format::eB8G8R8A8Unorm);
  auto normal = graph.add_color_target(hierro::Format::eR16G16B16A16F);
  auto world_pos = graph.add_color_target(hierro::Format::eR16G16B16A16F);
  auto depth = graph.add_depth_target(hierro::Format::eD32Sfloat);

  auto& gpass = graph.add_pass("gbuffer")
                  .read(texture)
                  .write(albedo, normal, world_pos, depth)
                  .clear_color(0.f, 0.f, 0.f, 1.f)
                  .clear_depth(1.f);
  auto& lpass = graph.add_pass("lighting")
                  .read(albedo, normal, world_pos)
                  .write_swapchain()
                  .clear_color(0.02f, 0.02f, 0.03f, 1.f);
  RETURN_IF_ERROR(gpass.attach_pipeline("shaders/gbuffer.spv"));
  RETURN_IF_ERROR(lpass.attach_pipeline("shaders/lighting.spv"));

  const auto* world_ptr = &world;
  gpass.on_execute(
    [world_ptr, mesh_address, texture](hierro::RenderContext& ctx) -> hierro::Status {
      const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
      UBO ubo {
        .model = glm::scale(
          glm::rotate(glm::mat4(1), t * glm::radians(30.f), glm::vec3(0, 1, 0)),
          glm::vec3(1.5f)
        ),
        .view = glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1)),
        .proj = glm::perspective(glm::radians(45.f), ctx.aspect_ratio(), 0.1f, 10.f),
      };
      ubo.proj[1][1] *= -1;
      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto img, ctx.sampled(texture));
      ctx.push_data(
        PushGBuffer { mesh_address.verts, mesh_address.indices, ubo_addr, img.image, img.sampler }
      );
      ctx.draw(mesh_address.index_count);
      return hierro::Ok();
    }
  );

  lpass.on_execute(
    [world_ptr, albedo, normal, world_pos](hierro::RenderContext& ctx) -> hierro::Status {
      const float t = float(world_ptr->resource<hierro::Time>().elapsed_seconds);
      LightUbo ubo;
      for (uint32_t i = 0; i < 8; ++i) {
        const float angle = t * 0.8f + float(i) * 0.78539816339f;
        ubo.lights[i].position = {
          std::cos(angle) * 2.6f,
          1.0f + std::sin(angle * 1.7f) * 0.4f,
          1.0f + std::sin(angle) * 2.6f,
          1.f,
        };
        ubo.lights[i].color = {
          0.5f + 0.5f * std::cos(angle),
          0.5f + 0.5f * std::cos(angle + 2.094f),
          0.5f + 0.5f * std::cos(angle + 4.188f),
          1.f,
        };
      }
      ubo.camera_pos = { 2.f, 2.f, 2.f, 1.f };
      ASSIGN_OR_RETURN(auto ubo_addr, ctx.upload_transient(ubo));
      ASSIGN_OR_RETURN(auto a, ctx.sampled(albedo));
      ASSIGN_OR_RETURN(auto n, ctx.sampled(normal));
      ASSIGN_OR_RETURN(auto p, ctx.sampled(world_pos));
      ctx.push_data(PushLight { a.image, n.image, p.image, a.sampler, ubo_addr });
      ctx.draw(3);
      return hierro::Ok();
    }
  );
  return hierro::Ok();
}

int main() {
  hierro::App app;
  app.add_plugin<hierro::WindowPlugin>(hierro::WindowConfig { 1280, 720, "Hierro Deferred" })
    .add_plugin<hierro::TimePlugin>()
    .add_plugin<hierro::RenderPlugin>()
    .add_system(hierro::Stage::Startup, setup_deferred);
  EXIT_IF_ERROR(app.run());
}
