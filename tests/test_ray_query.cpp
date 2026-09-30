#include "hierro/renderer/acceleration_structure.hpp"
#include "hierro/renderer/buffer.hpp"
#include "hierro/renderer/renderer.hpp"
#include "hierro/renderer/vertex.hpp"
#include "hierro/fs.hpp"
#include "hierro/status.hpp"
#include "../src/renderer/vk_result.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

#include "check.hpp"

namespace {

hierro::Status run() {
  ASSIGN_OR_RETURN(auto canvas, hierro::Canvas::create(hierro::CanvasSpec::headless(8, 8)));
  ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init(*canvas));
  if (!renderer->device->ray_query_enabled) {
    printf("[SKIP] physical device does not expose VK_KHR_ray_query\n");
    return hierro::Ok();
  }

  hierro::MeshData mesh;
  mesh.vertices = {
    { glm::vec3(-1.f, -1.f, -3.f), glm::vec3(1.f), glm::vec2(0.f, 0.f) },
    { glm::vec3(1.f, -1.f, -3.f), glm::vec3(1.f), glm::vec2(1.f, 0.f) },
    { glm::vec3(0.f, 1.f, -3.f), glm::vec3(1.f), glm::vec2(0.5f, 1.f) },
  };
  mesh.indices = { 0, 1, 2 };
  ASSIGN_OR_RETURN(auto geometry, renderer->create_geometry(std::move(mesh)));
  ASSIGN_OR_RETURN(
    auto blas,
    hierro::AccelerationStructure::build_bottom_level(*renderer, geometry)
  );
  const std::array instances { hierro::RayTracingInstance { .bottom_level = blas.get() } };
  ASSIGN_OR_RETURN(auto tlas, hierro::AccelerationStructure::build_top_level(*renderer, instances));
  test::check(blas->address() != 0 && tlas->address() != 0, "hardware BLAS and TLAS build");

  const std::array rays {
    hierro::RayQueryRay { { 0.f, 0.f, 0.f }, 0.001f, { 0.f, 0.f, -1.f }, 100.f },
    hierro::RayQueryRay { { 2.f, 0.f, 0.f }, 0.001f, { 0.f, 0.f, -1.f }, 100.f },
  };
  ASSIGN_OR_RETURN(
    auto ray_input,
    hierro::Buffer::init(
      *renderer,
      vk::BufferCreateInfo().setSize(sizeof(rays)).setUsage(vk::BufferUsageFlagBits::eStorageBuffer)
    )
  );
  RETURN_IF_ERROR(ray_input->write(rays.data(), sizeof(rays)));
  ASSIGN_OR_RETURN(
    auto output,
    hierro::Buffer::init(
      *renderer,
      vk::BufferCreateInfo()
        .setSize(2 * sizeof(hierro::RayQueryHit))
        .setUsage(vk::BufferUsageFlagBits::eStorageBuffer),
      hierro::Buffer::HostAccess::eRandom
    )
  );

  const std::array bindings {
    vk::DescriptorSetLayoutBinding()
      .setBinding(0)
      .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eCompute),
    vk::DescriptorSetLayoutBinding()
      .setBinding(1)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eCompute),
    vk::DescriptorSetLayoutBinding()
      .setBinding(2)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eCompute),
  };
  VK_ASSIGN_OR_RETURN(
    auto set_layout,
    renderer->device->device.createDescriptorSetLayout(
      vk::DescriptorSetLayoutCreateInfo().setBindings(bindings)
    )
  );
  const std::array pool_sizes {
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
    vk::DescriptorPoolSize().setType(vk::DescriptorType::eStorageBuffer).setDescriptorCount(2),
  };
  VK_ASSIGN_OR_RETURN(
    auto descriptor_pool,
    renderer->device->device.createDescriptorPool(
      vk::DescriptorPoolCreateInfo()
        .setFlags(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet)
        .setMaxSets(1)
        .setPoolSizes(pool_sizes)
    )
  );
  const std::array set_layouts { *set_layout };
  VK_ASSIGN_OR_RETURN(
    auto descriptor_sets,
    renderer->device->device.allocateDescriptorSets(
      vk::DescriptorSetAllocateInfo().setDescriptorPool(*descriptor_pool).setSetLayouts(set_layouts)
    )
  );
  auto& descriptor_set = descriptor_sets.front();
  const std::array acceleration_structures { tlas->handle() };
  auto as_write_info = vk::WriteDescriptorSetAccelerationStructureKHR().setAccelerationStructures(
    acceleration_structures
  );
  auto ray_input_info = vk::DescriptorBufferInfo()
                          .setBuffer(ray_input->buffer)
                          .setOffset(0)
                          .setRange(ray_input->size());
  auto output_info =
    vk::DescriptorBufferInfo().setBuffer(output->buffer).setOffset(0).setRange(output->size());
  const std::array writes {
    vk::WriteDescriptorSet()
      .setPNext(&as_write_info)
      .setDstSet(*descriptor_set)
      .setDstBinding(0)
      .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
    vk::WriteDescriptorSet()
      .setDstSet(*descriptor_set)
      .setDstBinding(1)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setPBufferInfo(&ray_input_info),
    vk::WriteDescriptorSet()
      .setDstSet(*descriptor_set)
      .setDstBinding(2)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setPBufferInfo(&output_info),
  };
  renderer->device->device.updateDescriptorSets(writes, {});

  ASSIGN_OR_RETURN(auto shader_bytes, hierro::read_to_bytes("shaders/ray_query.spv"));
  VK_ASSIGN_OR_RETURN(
    auto shader_module,
    renderer->device->device.createShaderModule(
      vk::ShaderModuleCreateInfo()
        .setCodeSize(shader_bytes.size())
        .setPCode(reinterpret_cast<const uint32_t*>(shader_bytes.data()))
    )
  );
  const std::array pipeline_set_layouts { *set_layout };
  const std::array push_constant_ranges {
    vk::PushConstantRange()
      .setStageFlags(vk::ShaderStageFlagBits::eCompute)
      .setOffset(0)
      .setSize(sizeof(uint32_t)),
  };
  VK_ASSIGN_OR_RETURN(
    auto pipeline_layout,
    renderer->device->device.createPipelineLayout(
      vk::PipelineLayoutCreateInfo()
        .setSetLayouts(pipeline_set_layouts)
        .setPushConstantRanges(push_constant_ranges)
    )
  );
  auto shader_stage = vk::PipelineShaderStageCreateInfo()
                        .setStage(vk::ShaderStageFlagBits::eCompute)
                        .setModule(*shader_module)
                        .setPName("compMain");
  VK_ASSIGN_OR_RETURN(
    auto pipeline,
    renderer->device->device.createComputePipeline(
      nullptr,
      vk::ComputePipelineCreateInfo().setStage(shader_stage).setLayout(*pipeline_layout)
    )
  );

  const auto raw_pipeline = *pipeline;
  const auto raw_layout = *pipeline_layout;
  const auto raw_descriptor_set = *descriptor_set;
  const auto raw_output_buffer = output->buffer;
  const auto output_buffer_size = output->size();
  constexpr uint32_t ray_count = rays.size();
  auto& pass = renderer->graph().add_pass("inline_ray_query").compute();
  pass.on_execute(
    [raw_pipeline,
     raw_layout,
     raw_descriptor_set,
     raw_output_buffer,
     output_buffer_size,
     ray_count](hierro::RenderContext& context) -> hierro::Status {
      context.cmd.bindPipeline(vk::PipelineBindPoint::eCompute, raw_pipeline);
      const std::array descriptor_sets { raw_descriptor_set };
      context.cmd
        .bindDescriptorSets(vk::PipelineBindPoint::eCompute, raw_layout, 0, descriptor_sets, {});
      context.cmd.pushConstants(
        raw_layout,
        vk::ShaderStageFlagBits::eCompute,
        0,
        sizeof(ray_count),
        &ray_count
      );
      context.dispatch((ray_count + 63) / 64, 1, 1);
      const auto host_read = vk::BufferMemoryBarrier2()
                               .setSrcStageMask(vk::PipelineStageFlagBits2::eComputeShader)
                               .setSrcAccessMask(vk::AccessFlagBits2::eShaderWrite)
                               .setDstStageMask(vk::PipelineStageFlagBits2::eHost)
                               .setDstAccessMask(vk::AccessFlagBits2::eHostRead)
                               .setBuffer(raw_output_buffer)
                               .setOffset(0)
                               .setSize(output_buffer_size);
      context.cmd.pipelineBarrier2(vk::DependencyInfo().setBufferMemoryBarriers(host_read));
      return hierro::Ok();
    }
  );
  RETURN_IF_ERROR(renderer->render_frame());
  RETURN_IF_ERROR(output->invalidate());

  const auto* result = reinterpret_cast<const hierro::RayQueryHit*>(output->mapped().data());
  const bool center_hit = result[0].hit != 0 && std::abs(result[0].distance - 3.f) < 1e-3f;
  const bool outside_miss = result[1].hit == 0;
  test::check(center_hit, "inline ray query returns the triangle hit and world distance");
  test::check(outside_miss, "inline ray query rejects a ray outside the triangle");
  return hierro::Ok();
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
  return test::report();
}
