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

    struct PushGBuffer {
      uint32_t texture_index;
      uint32_t sampler_index;
      vk::DeviceSize ubo;
    } push_gbuffer;

    struct PushLighting {
      uint32_t texture_index;
      uint32_t sampler_index;
    } push_lighting {};

    std::tie(push_gbuffer.texture_index, push_gbuffer.sampler_index) =
      app->renderer->descriptor_heap->alloc_texture(*texture);
    push_gbuffer.ubo = uniform_buffer->get_address();

    vk::SamplerCreateInfo gbuffer_sampler_info =
      texture->sampler_info; // clamp LOD (1 mip)
    gbuffer_sampler_info.setMaxLod(0.0f).setMinLod(0.0f).setMipmapMode(
      vk::SamplerMipmapMode::eNearest
    );
    uint32_t gbuffer_sampler_index =
      app->renderer->descriptor_heap->alloc_sampler(gbuffer_sampler_info);
    push_lighting.sampler_index = gbuffer_sampler_index;

    auto surface_format = app->renderer->swapchain->surface_format.format;
    auto gbuffer_format = vk::Format::eB8G8R8A8Unorm; // UNORM G-buffer

    ASSIGN_OR_RETURN(
      auto gbuffer_pipeline,
      hierro::Pipeline::init(
        app->renderer.get(),
        "shaders/gbuffer.spv",
        { gbuffer_format, gbuffer_format },
        vk::Format::eD32Sfloat,
        vk::SampleCountFlagBits::e1,
        true
      )
    );
    ASSIGN_OR_RETURN(
      auto lighting_pipeline,
      hierro::Pipeline::init(
        app->renderer.get(),
        "shaders/lighting.spv",
        { surface_format },
        vk::Format::eUndefined,
        vk::SampleCountFlagBits::e1,
        false
      )
    );

    auto& graph = app->renderer->render_graph;
    auto albedo_target =
      graph->add_color_target(gbuffer_format, vk::SampleCountFlagBits::e1);
    auto normal_target =
      graph->add_color_target(gbuffer_format, vk::SampleCountFlagBits::e1);
    auto depth_target = graph->add_depth_target(
      vk::Format::eD32Sfloat,
      vk::SampleCountFlagBits::e1
    );

    auto* gbuffer_pass = graph->add_pass("gbuffer");
    gbuffer_pass->write(albedo_target, normal_target, depth_target);
    gbuffer_pass->clear_color(vk::ClearColorValue(0.f, 0.f, 0.f, 1.f))
      ->clear_depth(1.f);
    gbuffer_pass->execute(
      [&](vk::raii::CommandBuffer& cb, hierro::Context* ctx) -> absl::Status {
        ASSIGN_OR_RETURN(
          auto info,
          gbuffer_pass
            ->build_rendering_info(ctx, app->renderer->swapchain->extent)
        );
        cb.beginRendering(*info);
        cb.bindPipeline(
          vk::PipelineBindPoint::eGraphics,
          gbuffer_pipeline->pipeline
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
          vk::PushDataInfoEXT().setData({ &push_gbuffer, sizeof(push_gbuffer) })
        );
        cb.drawIndexed(indices.size(), 1, 0, 0, 0);
        cb.endRendering();
        return absl::OkStatus();
      }
    );

    auto* lighting_pass = graph->add_pass("lighting");
    lighting_pass->read(albedo_target, normal_target)
      ->write(hierro::SWAPCHAIN_ID);
    lighting_pass->clear_color(vk::ClearColorValue(0.1f, 0.1f, 0.2f, 1.f));
    bool gbuffer_descriptor_allocated = false;
    lighting_pass->execute(
      [&, albedo_target](vk::raii::CommandBuffer& cb, hierro::Context* ctx)
        -> absl::Status {
        if (!gbuffer_descriptor_allocated) {
          auto result = ctx->get_image(albedo_target);
          if (result.ok()) {
            auto* image = *result;
            push_lighting.texture_index =
              app->renderer->descriptor_heap->alloc_image(
                image->image_view_info
              );
            gbuffer_descriptor_allocated = true;
            spdlog::info(
              "deferred: allocated G-buffer descriptor tex={} samp={}",
              push_lighting.texture_index,
              push_lighting.sampler_index
            );
            app->renderer->descriptor_heap->bind(cb); // rebind after alloc
          }
        }
        if (!gbuffer_descriptor_allocated) {
          ASSIGN_OR_RETURN(
            auto info,
            lighting_pass
              ->build_rendering_info(ctx, app->renderer->swapchain->extent)
          );
          cb.beginRendering(*info);
          cb.endRendering();
          return absl::OkStatus();
        }
        ASSIGN_OR_RETURN(
          auto info,
          lighting_pass
            ->build_rendering_info(ctx, app->renderer->swapchain->extent)
        );
        cb.beginRendering(*info);
        cb.bindPipeline(
          vk::PipelineBindPoint::eGraphics,
          lighting_pipeline->pipeline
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
        cb.pushDataEXT(
          vk::PushDataInfoEXT().setData(
            { &push_lighting, sizeof(push_lighting) }
          )
        );
        cb.draw(3, 1, 0, 0);
        cb.endRendering();
        return absl::OkStatus();
      }
    );

    RETURN_IF_ERROR(app->run());
    return absl::OkStatus();
  }

  void update_ubo(hierro::Buffer& buffer) {
    static auto start = std::chrono::high_resolution_clock::now();
    float time = std::chrono::duration<float>(
                   std::chrono::high_resolution_clock::now() - start
    )
                   .count();
    UniformBufferObject ubo {};
    ubo.model =
      glm::rotate(glm::mat4(1), time * glm::radians(30.f), glm::vec3(0, 0, 1));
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
