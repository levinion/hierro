#include "hierro/renderer/pipeline.hpp"
#include "hierro/status.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/fs.hpp"

namespace hierro {

absl::StatusOr<std::unique_ptr<Pipeline>>
Pipeline::init(Renderer* renderer, std::string shader_path) {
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

  // dynamic state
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

  // vertex input
  auto binding_description = Vertex::get_binding_description();
  auto attribute_descriptions = Vertex::get_attribute_descriptions();
  auto vertex_input_info =
    vk::PipelineVertexInputStateCreateInfo()
      .setVertexBindingDescriptionCount(1)
      .setPVertexBindingDescriptions(&binding_description)
      .setVertexAttributeDescriptionCount(attribute_descriptions.size())
      .setPVertexAttributeDescriptions(attribute_descriptions.data());

  auto input_assembly = vk::PipelineInputAssemblyStateCreateInfo().setTopology(
    vk::PrimitiveTopology::eTriangleList
  );

  auto rasterizer = vk::PipelineRasterizationStateCreateInfo()
                      .setDepthClampEnable(vk::False)
                      .setRasterizerDiscardEnable(vk::False)
                      .setPolygonMode(vk::PolygonMode::eFill)
                      .setCullMode(vk::CullModeFlagBits::eBack)
                      .setFrontFace(vk::FrontFace::eCounterClockwise)
                      .setDepthBiasEnable(vk::False)
                      .setLineWidth(1.0f);

  auto multisampling = vk::PipelineMultisampleStateCreateInfo()
                         .setRasterizationSamples(renderer->msaa_samples)
                         .setSampleShadingEnable(vk::True);

  // blend
  auto color_blend_attachment =
    vk::PipelineColorBlendAttachmentState()
      .setBlendEnable(vk::True)
      .setColorWriteMask(
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
        | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA
      )
      .setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
      .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
      .setColorBlendOp(vk::BlendOp::eAdd)
      .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
      .setDstAlphaBlendFactor(vk::BlendFactor::eZero)
      .setAlphaBlendOp(vk::BlendOp::eAdd);

  auto color_blending = vk::PipelineColorBlendStateCreateInfo()
                          .setLogicOpEnable(vk::False)
                          .setLogicOp(vk::LogicOp::eCopy)
                          .setAttachmentCount(1)
                          .setPAttachments(&color_blend_attachment);

  auto depth_stencil = vk::PipelineDepthStencilStateCreateInfo()
                         .setDepthTestEnable(vk::True)
                         .setDepthWriteEnable(vk::True)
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
      .setLayout(
        nullptr
      ) // no layout here since we use descriptor heap here and no need any binding
      .setRenderPass(nullptr)
      .setSubpass(0);

  auto depth_format = vk::Format::eD32Sfloat;

  auto pipeline_rendering_create_info =
    vk::PipelineRenderingCreateInfo()
      .setColorAttachmentCount(1)
      .setPColorAttachmentFormats(&renderer->swapchain->surface_format.format)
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
