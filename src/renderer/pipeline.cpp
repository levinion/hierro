#include "hierro/renderer/pipeline.hpp"
#include "hierro/renderer/format.hpp"

#include "hierro/renderer/device.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/status.hpp"
#include "renderer/vk_result.hpp"
#include "hierro/fs.hpp"

namespace hierro {
namespace {
  hierro::StatusOr<std::filesystem::path>
  resolve_shader_path(const std::filesystem::path& path, BindingModel model) {
    if (model != BindingModel::eBindlessSet) {
      return path;
    }
    auto bindless = path;
    bindless.replace_extension(".bindless.spv");
    std::error_code error;
    if (!std::filesystem::exists(bindless, error)) {
      return hierro::NotFound(
        "bindless shader not found: " + bindless.string()
        + " (the device selected the bindless descriptor set backend; "
          "rebuild the shaders so the .bindless.spv variant is generated)"
      );
    }
    return bindless;
  }
} // namespace

hierro::StatusOr<std::unique_ptr<Pipeline>>
Pipeline::create(Renderer& renderer_, PipelineDesc desc) {
  auto pipeline = std::make_unique<Pipeline>();
  pipeline->is_compute = desc.compute;

  ASSIGN_OR_RETURN(
    auto shader_path,
    resolve_shader_path(desc.shader, renderer_.device->binding_model)
  );
  ASSIGN_OR_RETURN(auto shader_code, hierro::read_to_bytes(shader_path));
  ASSIGN_OR_RETURN(auto shader_module, renderer_.create_shader_module(shader_code));

  const bool bindless = renderer_.device->binding_model == BindingModel::eBindlessSet;
  const vk::PipelineLayout pipeline_layout =
    bindless ? renderer_.descriptor_heap->pipeline_layout() : vk::PipelineLayout {};
  if (bindless && !pipeline_layout) {
    return hierro::NotInitialized("Pipeline::create: bindless pipeline layout is missing");
  }

  if (desc.compute) {
    auto comp_stage = vk::PipelineShaderStageCreateInfo()
                        .setStage(vk::ShaderStageFlagBits::eCompute)
                        .setModule(shader_module)
                        .setPName("compMain");
    auto compute_info =
      vk::ComputePipelineCreateInfo().setStage(comp_stage).setLayout(pipeline_layout);
    if (bindless) {
      VK_ASSIGN_OR_RETURN(
        pipeline->pipeline,
        renderer_.device->device.createComputePipeline(nullptr, compute_info)
      );
    } else {
      auto flags2 = vk::PipelineCreateFlags2CreateInfoKHR().setFlags(
        vk::PipelineCreateFlagBits2KHR::eDescriptorHeapEXT
      );
      vk::StructureChain chain = { compute_info, flags2 };
      VK_ASSIGN_OR_RETURN(
        pipeline->pipeline,
        renderer_.device->device
          .createComputePipeline(nullptr, chain.get<vk::ComputePipelineCreateInfo>())
      );
    }
    renderer_.device->set_name(*pipeline->pipeline, "pipe:" + desc.shader.string() + ":compute");
    return pipeline;
  }

  std::vector<vk::Format> vk_colors;
  vk_colors.reserve(desc.color_formats.size());
  for (auto f : desc.color_formats) {
    vk_colors.push_back(to_vk(f));
  }
  vk::Format vk_depth = to_vk(desc.depth_format);
  if (vk_colors.empty() && vk_depth == vk::Format::eUndefined) {
    // Headless has no swapchain; get_color_format() falls back to the canvas.
    vk_colors.push_back(renderer_.get_color_format());
  }

  auto vert_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eVertex)
                                  .setModule(shader_module)
                                  .setPName("vertMain");

  auto frag_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eFragment)
                                  .setModule(shader_module)
                                  .setPName("fragMain");

  vk::PipelineShaderStageCreateInfo shader_stages[] = { vert_shader_stage_info,
                                                        frag_shader_stage_info };

  std::vector<vk::DynamicState> dynamic_states = { vk::DynamicState::eViewport,
                                                   vk::DynamicState::eScissor };
  auto dynamic_state = vk::PipelineDynamicStateCreateInfo()
                         .setDynamicStateCount(static_cast<uint32_t>(dynamic_states.size()))
                         .setPDynamicStates(dynamic_states.data());

  auto viewport_state =
    vk::PipelineViewportStateCreateInfo().setViewportCount(1).setScissorCount(1);

  vk::PipelineVertexInputStateCreateInfo vertex_input_info =
    vk::PipelineVertexInputStateCreateInfo()
      .setVertexBindingDescriptionCount(0)
      .setVertexAttributeDescriptionCount(0);

  auto input_assembly =
    vk::PipelineInputAssemblyStateCreateInfo().setTopology(vk::PrimitiveTopology::eTriangleList);

  auto rasterizer = vk::PipelineRasterizationStateCreateInfo()
                      .setDepthClampEnable(vk::False)
                      .setRasterizerDiscardEnable(vk::False)
                      .setPolygonMode(vk::PolygonMode::eFill)
                      .setCullMode(vk::CullModeFlagBits::eNone)
                      .setFrontFace(vk::FrontFace::eCounterClockwise)
                      .setDepthBiasEnable(vk::False)
                      .setLineWidth(1.0f);

  auto multisampling = vk::PipelineMultisampleStateCreateInfo()
                         .setRasterizationSamples(vk::SampleCountFlagBits::e1)
                         .setSampleShadingEnable(vk::False);

  std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments;
  for (size_t i = 0; i < vk_colors.size(); ++i) {
    blend_attachments.push_back(
      vk::PipelineColorBlendAttachmentState().setBlendEnable(vk::False).setColorWriteMask(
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

  bool has_depth = vk_depth != vk::Format::eUndefined;
  auto depth_stencil = vk::PipelineDepthStencilStateCreateInfo()
                         .setDepthTestEnable(has_depth)
                         .setDepthWriteEnable(has_depth)
                         .setDepthCompareOp(vk::CompareOp::eLess)
                         .setDepthBoundsTestEnable(vk::False)
                         .setStencilTestEnable(vk::False);

  auto graphics_pipeline_create_info = vk::GraphicsPipelineCreateInfo()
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
                                         .setLayout(pipeline_layout)
                                         .setRenderPass(nullptr)
                                         .setSubpass(0);

  auto pipeline_rendering_create_info = vk::PipelineRenderingCreateInfo()
                                          .setColorAttachmentCount(vk_colors.size())
                                          .setPColorAttachmentFormats(vk_colors.data())
                                          .setDepthAttachmentFormat(vk_depth);

  if (bindless) {
    vk::StructureChain pipeline_create_info_chain = { graphics_pipeline_create_info,
                                                      pipeline_rendering_create_info };
    VK_ASSIGN_OR_RETURN(
      pipeline->pipeline,
      renderer_.device->device.createGraphicsPipeline(
        nullptr,
        pipeline_create_info_chain.get<vk::GraphicsPipelineCreateInfo>()
      )
    );
  } else {
    auto pipeline_flags2 = vk::PipelineCreateFlags2CreateInfoKHR().setFlags(
      vk::PipelineCreateFlagBits2KHR::eDescriptorHeapEXT
    );
    vk::StructureChain pipeline_create_info_chain = { graphics_pipeline_create_info,
                                                      pipeline_rendering_create_info,
                                                      pipeline_flags2 };
    VK_ASSIGN_OR_RETURN(
      pipeline->pipeline,
      renderer_.device->device.createGraphicsPipeline(
        nullptr,
        pipeline_create_info_chain.get<vk::GraphicsPipelineCreateInfo>()
      )
    );
  }
  renderer_.device->set_name(*pipeline->pipeline, "pipe:" + desc.shader.string() + ":graphics");
  return pipeline;
}
} // namespace hierro
