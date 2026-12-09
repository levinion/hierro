#include "hierro/render/pipeline.hpp"
#include "hierro/render/vulkan/vulkan_internal.hpp"
#include "hierro/render/vulkan/format.hpp"

#include "hierro/render/vulkan/descriptor_backend.hpp"
#include "hierro/render/vulkan/gpu_context.hpp"
#include "hierro/core/status.hpp"
#include "hierro/core/fs.hpp"
#include "hierro/render/embedded_shaders.hpp"
#include <cstring>

namespace hierro {
namespace {
  vk::CullModeFlags to_vk_cull_mode(CullMode mode) {
    switch (mode) {
      case CullMode::eNone:
        return vk::CullModeFlagBits::eNone;
      case CullMode::eBack:
        return vk::CullModeFlagBits::eBack;
      case CullMode::eFront:
        return vk::CullModeFlagBits::eFront;
    }
    return vk::CullModeFlagBits::eNone;
  }

  vk::FrontFace to_vk_front_face(FrontFace face) {
    switch (face) {
      case FrontFace::eCounterClockwise:
        return vk::FrontFace::eCounterClockwise;
      case FrontFace::eClockwise:
        return vk::FrontFace::eClockwise;
    }
    return vk::FrontFace::eCounterClockwise;
  }

  vk::PolygonMode to_vk_polygon_mode(PolygonMode mode) {
    switch (mode) {
      case PolygonMode::eFill:
        return vk::PolygonMode::eFill;
      case PolygonMode::eLine:
        return vk::PolygonMode::eLine;
    }
    return vk::PolygonMode::eFill;
  }

  vk::CompareOp to_vk_compare_op(CompareOp op) {
    switch (op) {
      case CompareOp::eLess:
        return vk::CompareOp::eLess;
      case CompareOp::eLessOrEqual:
        return vk::CompareOp::eLessOrEqual;
      case CompareOp::eGreater:
        return vk::CompareOp::eGreater;
      case CompareOp::eGreaterOrEqual:
        return vk::CompareOp::eGreaterOrEqual;
      case CompareOp::eAlways:
        return vk::CompareOp::eAlways;
    }
    return vk::CompareOp::eLess;
  }

  vk::PipelineColorBlendAttachmentState make_blend_attachment(BlendMode mode) {
    const auto color_write_mask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG
      | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    switch (mode) {
      case BlendMode::eNone:
        return vk::PipelineColorBlendAttachmentState().setBlendEnable(vk::False).setColorWriteMask(
          color_write_mask
        );
      case BlendMode::eAlpha:
        return vk::PipelineColorBlendAttachmentState()
          .setBlendEnable(vk::True)
          .setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
          .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
          .setColorBlendOp(vk::BlendOp::eAdd)
          .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
          .setDstAlphaBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
          .setAlphaBlendOp(vk::BlendOp::eAdd)
          .setColorWriteMask(color_write_mask);
      case BlendMode::eAdditive:
        return vk::PipelineColorBlendAttachmentState()
          .setBlendEnable(vk::True)
          .setSrcColorBlendFactor(vk::BlendFactor::eSrcAlpha)
          .setDstColorBlendFactor(vk::BlendFactor::eOne)
          .setColorBlendOp(vk::BlendOp::eAdd)
          .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
          .setDstAlphaBlendFactor(vk::BlendFactor::eOne)
          .setAlphaBlendOp(vk::BlendOp::eAdd)
          .setColorWriteMask(color_write_mask);
      case BlendMode::ePremultipliedAlpha:
        return vk::PipelineColorBlendAttachmentState()
          .setBlendEnable(vk::True)
          .setSrcColorBlendFactor(vk::BlendFactor::eOne)
          .setDstColorBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
          .setColorBlendOp(vk::BlendOp::eAdd)
          .setSrcAlphaBlendFactor(vk::BlendFactor::eOne)
          .setDstAlphaBlendFactor(vk::BlendFactor::eOneMinusSrcAlpha)
          .setAlphaBlendOp(vk::BlendOp::eAdd)
          .setColorWriteMask(color_write_mask);
    }
    return vk::PipelineColorBlendAttachmentState().setColorWriteMask(color_write_mask);
  }
} // namespace

Pipeline::Pipeline() = default;

Pipeline::~Pipeline() = default;

Pipeline::Pipeline(Pipeline&&) noexcept = default;

Pipeline& Pipeline::operator=(Pipeline&&) noexcept = default;

std::unique_ptr<Pipeline> PipelineInternal::create(std::unique_ptr<Pipeline::Impl> impl) {
  std::unique_ptr<Pipeline> pipeline(new Pipeline());
  pipeline->impl_ = std::move(impl);
  return pipeline;
}

Pipeline::Impl& PipelineInternal::get(Pipeline& pipeline) {
  return *pipeline.impl_;
}

const Pipeline::Impl& PipelineInternal::get(const Pipeline& pipeline) {
  return *pipeline.impl_;
}

std::unique_ptr<Pipeline::Impl> PipelineInternal::take_impl(Pipeline& pipeline) {
  return std::move(pipeline.impl_);
}

void PipelineInternal::replace_impl(Pipeline& pipeline, std::unique_ptr<Pipeline::Impl> impl) {
  pipeline.impl_ = std::move(impl);
}

hierro::StatusOr<std::unique_ptr<Pipeline>> create_pipeline_impl(
  GpuContext& gpu,
  DescriptorBackend& descriptors,
  PipelineDesc desc,
  vk::Format fallback_color_format
) {
  auto impl = std::make_unique<Pipeline::Impl>();
  impl->is_compute = desc.compute;
  auto pipeline = PipelineInternal::create(std::move(impl));
  auto& pipeline_state = PipelineInternal::get(*pipeline);

  HIERRO_ASSIGN_OR_RETURN(auto shader_path, descriptors.resolve_shader_path(desc.shader));
  std::vector<char> shader_code;
  if (auto disk_code = hierro::read_to_bytes(shader_path); disk_code) {
    shader_code = std::move(*disk_code);
  } else {
    const std::string resolved_path = shader_path.generic_string();
    std::optional<std::span<const uint8_t>> embedded = find_embedded_shader(resolved_path);
    if (!embedded && !resolved_path.ends_with(".bindless.spv")) {
      embedded = find_embedded_shader(desc.shader.generic_string());
    }
    if (!embedded) {
      return hierro::NotFound("shader not found on disk or embedded: " + desc.shader.string());
    }
    shader_code.assign(
      reinterpret_cast<const char*>(embedded->data()),
      reinterpret_cast<const char*>(embedded->data() + embedded->size())
    );
  }
  if (shader_code.size() < sizeof(uint32_t)) {
    return hierro::InvalidArgument(
      "invalid SPIR-V shader '" + shader_path.string() + "': file is too short"
    );
  }
  uint32_t magic = 0;
  std::memcpy(&magic, shader_code.data(), sizeof(magic));
  if (magic != 0x07230203u) {
    return hierro::InvalidArgument(
      "invalid SPIR-V shader '" + shader_path.string() + "': bad magic number"
    );
  }
  HIERRO_ASSIGN_OR_RETURN(auto shader_module, gpu.create_shader_module(shader_code));

  if (desc.compute) {
    HIERRO_ASSIGN_OR_RETURN(
      pipeline_state.pipeline,
      descriptors.create_compute_pipeline(*shader_module, desc.compute_entry.c_str())
    );
    gpu.device->set_name(*pipeline_state.pipeline, "pipe:" + desc.shader.string() + ":compute");
    return pipeline;
  }

  std::vector<vk::Format> vk_colors;
  vk_colors.reserve(desc.color_formats.size());
  for (auto f : desc.color_formats) {
    vk_colors.push_back(to_vk(f));
  }
  vk::Format vk_depth = to_vk(desc.depth_format);
  if (vk_colors.empty() && vk_depth == vk::Format::eUndefined) {
    // Headless has no swapchain; get_color_format() falls back to the headless format.
    vk_colors.push_back(fallback_color_format);
  }

  if (
    desc.graphics.polygon_mode == PolygonMode::eLine && !gpu.device->fill_mode_non_solid_enabled
  ) {
    return hierro::Unsupported("line polygon mode requires the device fillModeNonSolid feature");
  }

  auto vert_shader_stage_info = vk::PipelineShaderStageCreateInfo()
                                  .setStage(vk::ShaderStageFlagBits::eVertex)
                                  .setModule(shader_module)
                                  .setPName(desc.graphics.vertex_entry.c_str());

  std::vector<vk::PipelineShaderStageCreateInfo> shader_stages;
  shader_stages.push_back(vert_shader_stage_info);
  if (!desc.graphics.fragment_entry.empty()) {
    shader_stages.push_back(
      vk::PipelineShaderStageCreateInfo()
        .setStage(vk::ShaderStageFlagBits::eFragment)
        .setModule(shader_module)
        .setPName(desc.graphics.fragment_entry.c_str())
    );
  }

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

  const auto topology = desc.graphics.topology == PrimitiveTopology::eLineList
    ? vk::PrimitiveTopology::eLineList
    : vk::PrimitiveTopology::eTriangleList;
  auto input_assembly = vk::PipelineInputAssemblyStateCreateInfo().setTopology(topology);

  auto rasterizer = vk::PipelineRasterizationStateCreateInfo()
                      .setDepthClampEnable(vk::False)
                      .setRasterizerDiscardEnable(vk::False)
                      .setPolygonMode(to_vk_polygon_mode(desc.graphics.polygon_mode))
                      .setCullMode(to_vk_cull_mode(desc.graphics.cull_mode))
                      .setFrontFace(to_vk_front_face(desc.graphics.front_face))
                      .setDepthBiasEnable(desc.graphics.depth_bias ? vk::True : vk::False)
                      .setDepthBiasConstantFactor(desc.graphics.depth_bias_constant)
                      .setDepthBiasSlopeFactor(desc.graphics.depth_bias_slope)
                      .setDepthBiasClamp(0.0f)
                      .setLineWidth(1.0f);

  auto multisampling = vk::PipelineMultisampleStateCreateInfo()
                         .setRasterizationSamples(to_vk(desc.graphics.samples))
                         .setSampleShadingEnable(vk::False);

  std::vector<vk::PipelineColorBlendAttachmentState> blend_attachments;
  for (size_t i = 0; i < vk_colors.size(); ++i) {
    blend_attachments.push_back(make_blend_attachment(desc.graphics.blend));
  }
  auto color_blending = vk::PipelineColorBlendStateCreateInfo()
                          .setLogicOpEnable(vk::False)
                          .setLogicOp(vk::LogicOp::eCopy)
                          .setAttachmentCount(blend_attachments.size())
                          .setPAttachments(blend_attachments.data());

  bool has_depth = vk_depth != vk::Format::eUndefined;
  auto depth_stencil = vk::PipelineDepthStencilStateCreateInfo()
                         .setDepthTestEnable(has_depth && desc.graphics.depth_test)
                         .setDepthWriteEnable(has_depth && desc.graphics.depth_write)
                         .setDepthCompareOp(to_vk_compare_op(desc.graphics.depth_compare))
                         .setDepthBoundsTestEnable(vk::False)
                         .setStencilTestEnable(vk::False);

  auto graphics_pipeline_create_info = vk::GraphicsPipelineCreateInfo()
                                         .setStageCount(static_cast<uint32_t>(shader_stages.size()))
                                         .setPStages(shader_stages.data())
                                         .setPVertexInputState(&vertex_input_info)
                                         .setPInputAssemblyState(&input_assembly)
                                         .setPViewportState(&viewport_state)
                                         .setPRasterizationState(&rasterizer)
                                         .setPMultisampleState(&multisampling)
                                         .setPColorBlendState(&color_blending)
                                         .setPDynamicState(&dynamic_state)
                                         .setPDepthStencilState(&depth_stencil)
                                         .setRenderPass(nullptr)
                                         .setSubpass(0);

  auto pipeline_rendering_create_info = vk::PipelineRenderingCreateInfo()
                                          .setColorAttachmentCount(vk_colors.size())
                                          .setPColorAttachmentFormats(vk_colors.data())
                                          .setDepthAttachmentFormat(vk_depth);

  HIERRO_ASSIGN_OR_RETURN(
    pipeline_state.pipeline,
    descriptors
      .create_graphics_pipeline(graphics_pipeline_create_info, pipeline_rendering_create_info)
  );
  gpu.device->set_name(*pipeline_state.pipeline, "pipe:" + desc.shader.string() + ":graphics");
  return pipeline;
}
} // namespace hierro
