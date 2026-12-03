#pragma once

#include "backend/vulkan/descriptor_backend.hpp"
#include "backend/vulkan/gpu_context.hpp"
#include "hierro/renderer/pipeline.hpp"
#include <vulkan/vulkan_raii.hpp>

namespace hierro {

struct Pipeline::Impl {
  vk::raii::Pipeline pipeline = nullptr;
  bool is_compute = false;
};

struct PipelineInternal {
  static std::unique_ptr<Pipeline> create(std::unique_ptr<Pipeline::Impl> impl);
  static Pipeline::Impl& get(Pipeline& pipeline);
  static const Pipeline::Impl& get(const Pipeline& pipeline);
};

hierro::StatusOr<std::unique_ptr<Pipeline>> create_pipeline_impl(
  GpuContext& gpu,
  DescriptorBackend& descriptors,
  PipelineDesc desc,
  vk::Format fallback_color_format
);

} // namespace hierro
