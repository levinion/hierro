#include "hierro/renderer/pipeline.hpp"
#include "hierro/status.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/fs.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Pipeline>>
Pipeline::init(Renderer* renderer, std::string shader_path) {
  return init(
    renderer,
    shader_path,
    { renderer->swapchain->surface_format.format },
    vk::Format::eD32Sfloat,
    true
  );
}

absl::StatusOr<std::unique_ptr<Pipeline>> Pipeline::init(
  Renderer* renderer,
  std::string shader_path,
  std::vector<vk::Format> color_formats,
  vk::Format depth_format,
  bool has_vertex_input
) {
  return init(
    renderer,
    shader_path,
    color_formats,
    depth_format,
    renderer->msaa_samples,
    has_vertex_input
  );
}

absl::StatusOr<std::unique_ptr<Pipeline>> Pipeline::init(
  Renderer* renderer,
  std::string shader_path,
  std::vector<vk::Format> color_formats,
  vk::Format depth_format,
  vk::SampleCountFlagBits samples,
  bool has_vertex_input
) {
  auto pipeline = std::make_unique<Pipeline>(renderer);

  ASSIGN_OR_RETURN(auto shader_code, hierro::read_to_bytes(shader_path));
  ASSIGN_OR_RETURN(
    auto shader_module,
    renderer->create_shader_module(shader_code)
  );

  auto vert_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eVertex)
                                  .setModule(shader_module)
                                  .setPName("vertMain");

  auto frag_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eFragment)
                                  .setModule(shader_module)
                                  .setPName("fragMain");

  vk::PipelineShaderStageCreateInfo shader_stages[] = {
    vert_shader_stage_info,
    frag_shader_stage_info
  };

  std::vector<vk::DynamicState> dynamic_states = { vk::DynamicState::eViewport,
                                                   vk::DynamicState::eScissor };
  auto dynamic_state =
    vk::PipelineDynamicStateCreateInfo()
      .setDynamicStateCount(static_cast<uint32_t>(dynamic_states.size()))
      .setPDynamicStates(dynamic_states.data());

  auto viewport_state =
    vk::PipelineViewportStateCreateInfo().setViewportCount(1).setScissorCount(
      1
    );

  auto binding_description = Vertex::get_binding_description();
  auto attribute_descriptions = Vertex::get_attribute_descriptions();
  vk::PipelineVertexInputStateCreateInfo vertex_input_info;
  if (has_vertex_input) {
    vertex_input_info.setVertexBindingDescriptionCount(1)
      .setPVertexBindingDescriptions(&binding_description)
      .setVertexAttributeDescriptionCount(attribute_descriptions.size())
      .setPVertexAttributeDescriptions(attribute_descriptions.data());
  } else {
    vertex_input_info.setVertexBindingDescriptionCount(0)
      .setVertexAttributeDescriptionCount(0);
  }

  auto input_assembly = vk::PipelineInputAssemblyStateCreateInfo().setTopology(
    vk::PrimitiveTopology::eTriangleList
  );

  auto rasterizer = vk::PipelineRasterizationStateCreateInfo()
                      .setDepthClampEnable(vk::False)
                      .setRasterizerDiscardEnable(vk::False)
                      .setPolygonMode(vk::PolygonMode::eFill)
                      .setCullMode(
                        has_vertex_input ? vk::CullModeFlagBits::eBack
                                         : vk::CullModeFlagBits::eNone
                      )
                      .setFrontFace(vk::FrontFace::eCounterClockwise)
                      .setDepthBiasEnable(vk::False)
                      .setLineWidth(1.0f);

  auto multisampling =
    vk::PipelineMultisampleStateCreateInfo()
      .setRasterizationSamples(samples)
      .setSampleShadingEnable(samples != vk::SampleCountFlagBits::e1);

  std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments;
  for (size_t i = 0; i < color_formats.size(); ++i) {
    blend_attachments.push_back(
      vk::PipelineColorBlendAttachmentState()
        .setBlendEnable(vk::False)
        .setColorWriteMask(
          vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
          | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
        )
    );
  }
  auto color_blending = vk::PipelineColorBlendStateCreateInfo()
                          .setLogicOpEnable(vk::False)
                          .setLogicOp(vk::LogicOp::eCopy)
                          .setAttachmentCount(blend_attachments.size())
                          .setPAttachments(blend_attachments.data());

  bool has_depth = depth_format != vk::Format::eUndefined;
  auto depth_stencil = vk::PipelineDepthStencilStateCreateInfo()
                         .setDepthTestEnable(has_depth)
                         .setDepthWriteEnable(has_depth)
                         .setDepthCompareOp(vk::CompareOp::eLess)
                         .setDepthBoundsTestEnable(vk::False)
                         .setStencilTestEnable(vk::False);

  auto graphics_pipeline_create_info =
    vk::GraphicsPipelineCreateInfo()
      .setStageCount(2)
      .setPStages(shader_stages)
      .setPVertexInputState(&vertex_input_info)
      .setPInputAssemblyState(&input_assembly)
      .setPViewportState(&viewport_state)
      .setPRasterizationState(&rasterizer)
      .setPMultisampleState(&multisampling)
      .setPColorBlendState(&color_blending)
      .setPDynamicState(&dynamic_state)
      .setPDepthStencilState(&depth_stencil)
      .setLayout(nullptr)
      .setRenderPass(nullptr)
      .setSubpass(0);

  auto pipeline_rendering_create_info =
    vk::PipelineRenderingCreateInfo()
      .setColorAttachmentCount(color_formats.size())
      .setPColorAttachmentFormats(color_formats.data())
      .setDepthAttachmentFormat(depth_format);

  auto pipeline_flags2 = vk::PipelineCreateFlags2CreateInfoKHR().setFlags(
    vk::PipelineCreateFlagBits2KHR::eDescriptorHeapEXT
  );

  vk::StructureChain pipeline_create_info_chain = {
    graphics_pipeline_create_info,
    pipeline_rendering_create_info,
    pipeline_flags2
  };

  VK_ASSIGN_OR_RETURN(
    pipeline->pipeline,
    renderer->device->device.createGraphicsPipeline(
      nullptr,
      pipeline_create_info_chain.get<vk::GraphicsPipelineCreateInfo>()
    )
  );
  return pipeline;
}

} // namespace hierro
