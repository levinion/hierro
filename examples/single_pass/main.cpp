#include <hierro/hierro.hpp>
#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

struct UniformBufferObject {
  alignas(16) glm::mat4 model;
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
};

struct Application {
  absl::Status run() {
    ASSIGN_OR_RETURN(this->app, hierro::Application::init());

    ASSIGN_OR_RETURN(auto model, hierro::Model::load("models/viking_room.obj"));
    auto [vertices, indices] = model->parse();
    ASSIGN_OR_RETURN(
      auto vertex_buffer,
      app->renderer->create_vertex_buffer(vertices)
    );
    ASSIGN_OR_RETURN(
      auto index_buffer,
      app->renderer->create_index_buffer(indices)
    );
    ASSIGN_OR_RETURN(
      auto texture,
      hierro::Texture::load(app->renderer.get(), "textures/viking_room.png")
    );
    ASSIGN_OR_RETURN(
      auto uniform_buffer,
      app->renderer->create_uniform_buffer(sizeof(UniformBufferObject))
    );

    struct PushData {
      uint32_t texture_index;
      uint32_t sampler_index;
      vk::DeviceSize ubo;
    } push_data;

    std::tie(push_data.texture_index, push_data.sampler_index) =
      app->renderer->descriptor_heap->alloc_texture(*texture);
    push_data.ubo = uniform_buffer->get_address();

    ASSIGN_OR_RETURN(
      auto graphics_pipeline,
      hierro::Pipeline::init(app->renderer.get(), "shaders/shader.spv")
    );

    auto& graph = app->renderer->render_graph;
    auto color = graph->add_color_target(
      vk::Format::eUndefined,
      app->renderer->msaa_samples
    );
    auto depth = graph->add_depth_target();

    auto* pass = graph->add_pass("main");
    if (color != hierro::INVALID_IMAGE_ID)
      pass->write(color, depth, hierro::SWAPCHAIN_ID);
    else
      pass->write(depth, hierro::SWAPCHAIN_ID);
    pass->clear_color(vk::ClearColorValue(0.f, 0.f, 0.f, 1.f))
      ->clear_depth(1.f);

    pass->execute(
      [&](vk::raii::CommandBuffer& cb, hierro::Context* ctx) -> absl::Status {
        ASSIGN_OR_RETURN(
          auto info,
          pass->build_rendering_info(ctx, app->renderer->swapchain->extent)
        );
        cb.beginRendering(*info);
        cb.bindPipeline(
          vk::PipelineBindPoint::eGraphics,
          graphics_pipeline->pipeline
        );
        cb.setViewport(
          0,
          vk::Viewport(
            0,
            0,
            float(app->renderer->swapchain->extent.width),
            float(app->renderer->swapchain->extent.height),
            0,
            1
          )
        );
        cb.setScissor(
          0,
          vk::Rect2D({ 0, 0 }, app->renderer->swapchain->extent)
        );
        cb.bindVertexBuffers(0, vertex_buffer->buffer, { 0 });
        cb.bindIndexBuffer(index_buffer->buffer, 0, vk::IndexType::eUint16);
        update_ubo(*uniform_buffer);
        cb.pushDataEXT(
          vk::PushDataInfoEXT().setData({ &push_data, sizeof(push_data) })
        );
        cb.drawIndexed(indices.size(), 1, 0, 0, 0);
        cb.endRendering();
        return absl::OkStatus();
      }
    );

    RETURN_IF_ERROR(app->run());
    return absl::OkStatus();
  }

  void update_ubo(hierro::Buffer& buffer) {
    static auto start = std::chrono::high_resolution_clock::now();
    float t = std::chrono::duration<float>(
                std::chrono::high_resolution_clock::now() - start
    )
                .count();
    UniformBufferObject ubo {};
    ubo.model =
      glm::rotate(glm::mat4(1), t * glm::radians(90.f), glm::vec3(0, 0, 1));
    ubo.view =
      glm::lookAt(glm::vec3(2, 2, 2), glm::vec3(0, 0, 0), glm::vec3(0, 0, 1));
    ubo.proj = glm::perspective(
      glm::radians(45.f),
      float(app->renderer->swapchain->extent.width)
        / float(app->renderer->swapchain->extent.height),
      0.1f,
      10.f
    );
    ubo.proj[1][1] *= -1;
    buffer.write(&ubo, sizeof(ubo));
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
