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

    bool use_msaa =
      app->renderer->msaa_samples != vk::SampleCountFlagBits::e1;
    if (use_msaa) {
      graph->add_texture(
        "color",
        vk::ImageCreateInfo()
          .setImageType(vk::ImageType::e2D)
          .setExtent(
            { app->renderer->swapchain->extent.width,
              app->renderer->swapchain->extent.height,
              1 }
          )
          .setMipLevels(1)
          .setFormat(app->renderer->swapchain->surface_format.format)
          .setTiling(vk::ImageTiling::eOptimal)
          .setUsage(vk::ImageUsageFlagBits::eColorAttachment)
          .setArrayLayers(1)
          .setSamples(app->renderer->msaa_samples)
          .setSharingMode(vk::SharingMode::eExclusive)
          .setInitialLayout(vk::ImageLayout::eUndefined)
      );
    }

    graph->add_texture(
      "depth",
      vk::ImageCreateInfo()
        .setImageType(vk::ImageType::e2D)
        .setExtent(
          { app->renderer->swapchain->extent.width,
            app->renderer->swapchain->extent.height,
            1 }
        )
        .setMipLevels(1)
        .setFormat(vk::Format::eD32Sfloat)
        .setTiling(vk::ImageTiling::eOptimal)
        .setUsage(vk::ImageUsageFlagBits::eDepthStencilAttachment)
        .setArrayLayers(1)
        .setSamples(app->renderer->msaa_samples)
        .setSharingMode(vk::SharingMode::eExclusive)
        .setInitialLayout(vk::ImageLayout::eUndefined)
    );

    if (use_msaa) {
      graph->add_pass("main")
        ->write("color", "depth", "swapchain")
        ->execute(
          [&](vk::raii::CommandBuffer& command_buffer, hierro::Context* ctx) {
            ASSIGN_OR_RETURN(auto color_image, ctx->get_image("color"));
            ASSIGN_OR_RETURN(auto swapchain_image, ctx->get_image("swapchain"));
            auto color_attachment_info =
              vk::RenderingAttachmentInfo()
                .setImageView(*color_image->image_view)
                .setImageLayout(vk::ImageLayout::eGeneral)
                .setResolveMode(vk::ResolveModeFlagBits::eAverage)
                .setResolveImageView(*swapchain_image->image_view)
                .setResolveImageLayout(vk::ImageLayout::eGeneral)
                .setLoadOp(vk::AttachmentLoadOp::eClear)
                .setStoreOp(vk::AttachmentStoreOp::eStore)
                .setClearValue(
                  vk::ClearValue().setColor(
                    vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f)
                  )
                );

            ASSIGN_OR_RETURN(auto depth_image, ctx->get_image("depth"));
            auto depth_attachment_info =
              vk::RenderingAttachmentInfo()
                .setImageView(*depth_image->image_view)
                .setImageLayout(vk::ImageLayout::eGeneral)
                .setLoadOp(vk::AttachmentLoadOp::eClear)
                .setStoreOp(vk::AttachmentStoreOp::eDontCare)
                .setClearValue(
                  vk::ClearValue().setDepthStencil(
                    vk::ClearDepthStencilValue(1.0f, 0)
                  )
                );

            command_buffer.beginRendering(
              vk::RenderingInfo()
                .setRenderArea(
                  vk::Rect2D({ 0, 0 }, app->renderer->swapchain->extent)
                )
                .setLayerCount(1)
                .setColorAttachments(color_attachment_info)
                .setPDepthAttachment(&depth_attachment_info)
            );

          command_buffer.bindPipeline(
            vk::PipelineBindPoint::eGraphics,
            graphics_pipeline->pipeline
          );

          command_buffer.setViewport(
            0,
            vk::Viewport(
              0.0f,
              0.0f,
              static_cast<float>(app->renderer->swapchain->extent.width),
              static_cast<float>(app->renderer->swapchain->extent.height),
              0.0f,
              1.0f
            )
          );
          command_buffer.setScissor(
            0,
            vk::Rect2D(vk::Offset2D(0, 0), app->renderer->swapchain->extent)
          );

            command_buffer.bindVertexBuffers(0, vertex_buffer->buffer, { 0 });

            command_buffer
              .bindIndexBuffer(index_buffer->buffer, 0, vk::IndexType::eUint16);

            update_ubo(*uniform_buffer);

            auto push_data_info =
              vk::PushDataInfoEXT().setData({ &push_data, sizeof(PushData) });
            command_buffer.pushDataEXT(push_data_info);

            command_buffer.drawIndexed(indices.size(), 1, 0, 0, 0);

            command_buffer.endRendering();

            return absl::OkStatus();
          }
        );
    } else {
      graph->add_pass("main")
        ->write("depth", "swapchain")
        ->execute(
          [&](vk::raii::CommandBuffer& command_buffer, hierro::Context* ctx) {
            ASSIGN_OR_RETURN(auto swapchain_image, ctx->get_image("swapchain"));
            auto color_attachment_info =
              vk::RenderingAttachmentInfo()
                .setImageView(*swapchain_image->image_view)
                .setImageLayout(vk::ImageLayout::eGeneral)
                .setLoadOp(vk::AttachmentLoadOp::eClear)
                .setStoreOp(vk::AttachmentStoreOp::eStore)
                .setClearValue(
                  vk::ClearValue().setColor(
                    vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f)
                  )
                );
            ASSIGN_OR_RETURN(auto depth_image, ctx->get_image("depth"));
            auto depth_attachment_info =
              vk::RenderingAttachmentInfo()
                .setImageView(*depth_image->image_view)
                .setImageLayout(vk::ImageLayout::eGeneral)
                .setLoadOp(vk::AttachmentLoadOp::eClear)
                .setStoreOp(vk::AttachmentStoreOp::eDontCare)
                .setClearValue(
                  vk::ClearValue().setDepthStencil(
                    vk::ClearDepthStencilValue(1.0f, 0)
                  )
                );
            command_buffer.beginRendering(
              vk::RenderingInfo()
                .setRenderArea(
                  vk::Rect2D({ 0, 0 }, app->renderer->swapchain->extent)
                )
                .setLayerCount(1)
                .setColorAttachments(color_attachment_info)
                .setPDepthAttachment(&depth_attachment_info)
            );
            command_buffer.bindPipeline(
              vk::PipelineBindPoint::eGraphics,
              graphics_pipeline->pipeline
            );
            command_buffer.setViewport(
              0,
              vk::Viewport(
                0.0f,
                0.0f,
                static_cast<float>(app->renderer->swapchain->extent.width),
                static_cast<float>(app->renderer->swapchain->extent.height),
                0.0f,
                1.0f
              )
            );
            command_buffer.setScissor(
              0,
              vk::Rect2D(vk::Offset2D(0, 0), app->renderer->swapchain->extent)
            );
            command_buffer.bindVertexBuffers(0, vertex_buffer->buffer, { 0 });
            command_buffer
              .bindIndexBuffer(index_buffer->buffer, 0, vk::IndexType::eUint16);
            update_ubo(*uniform_buffer);
            auto push_data_info =
              vk::PushDataInfoEXT().setData({ &push_data, sizeof(PushData) });
            command_buffer.pushDataEXT(push_data_info);
            command_buffer.drawIndexed(indices.size(), 1, 0, 0, 0);
            command_buffer.endRendering();
            return absl::OkStatus();
          }
        );
    }
    RETURN_IF_ERROR(app->run());
    return absl::OkStatus();
  }

  void update_ubo(hierro::Buffer& buffer) {
    static auto start_time = std::chrono::high_resolution_clock::now();
    auto current_time = std::chrono::high_resolution_clock::now();
    float time = std::chrono::duration<float, std::chrono::seconds::period>(
                   current_time - start_time
    )
                   .count();

    UniformBufferObject ubo {};

    ubo.model = glm::rotate(
      glm::mat4(1.0f),
      time * glm::radians(90.0f),
      glm::vec3(0.0f, 0.0f, 1.0f)
    );
    ubo.view = glm::lookAt(
      glm::vec3(2.0f, 2.0f, 2.0f),
      glm::vec3(0.0f, 0.0f, 0.0f),
      glm::vec3(0.0f, 0.0f, 1.0f)
    );
    ubo.proj = glm::perspective(
      glm::radians(45.0f),
      static_cast<float>(app->renderer->swapchain->extent.width)
        / static_cast<float>(app->renderer->swapchain->extent.height),
      0.1f,
      10.0f
    );
    // y = -y
    ubo.proj[1][1] *= -1;
    buffer.write(&ubo, sizeof(ubo));
  }

  std::unique_ptr<hierro::Application> app;
};

int main() {
  Application app;
  EXIT_IF_ERROR(app.run());
}
