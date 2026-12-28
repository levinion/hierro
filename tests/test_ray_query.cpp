#include "hierro/hierro.hpp"
#include "hierro/native/vulkan.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <utility>

#include "check.hpp"

namespace {
struct RayQueryRay {
  std::array<float, 3> origin {};
  float t_min = 0.001f;
  std::array<float, 3> direction { 0.f, 0.f, -1.f };
  float t_max = 1.0e30f;
};

struct RayQueryHit {
  float distance = 0.f;
  uint32_t instance_id = UINT32_MAX;
  uint32_t primitive_index = UINT32_MAX;
  uint32_t hit = 0;
};

static_assert(sizeof(RayQueryRay) == 32);
static_assert(sizeof(RayQueryHit) == 16);

template<typename T>
hierro::StatusOr<T> vk_try(vk::ResultValue<T>&& result) {
  if (result.result != vk::Result::eSuccess) {
    return hierro::DeviceError(vk::to_string(result.result));
  }
  return std::move(result.value);
}

#define VK_ASSIGN_OR_RETURN(lhs, rexpr) HIERRO_ASSIGN_OR_RETURN(lhs, vk_try((rexpr)))

hierro::Status run() {
  HIERRO_ASSIGN_OR_RETURN(auto renderer, hierro::Renderer::init_headless({ 8, 8 }));
  if (!hierro::native::vulkan::ray_query_enabled(*renderer)) {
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
  HIERRO_ASSIGN_OR_RETURN(auto geometry, renderer->create_geometry(std::move(mesh)));
  HIERRO_ASSIGN_OR_RETURN(
    auto blas,
    hierro::AccelerationStructure::build_bottom_level(*renderer, geometry)
  );
  const std::array instances { hierro::RayTracingInstance { .bottom_level = blas.get() } };
  HIERRO_ASSIGN_OR_RETURN(auto tlas, hierro::AccelerationStructure::build_top_level(*renderer, instances));
  test::check(blas->address() != 0 && tlas->address() != 0, "hardware BLAS and TLAS build");

  const std::array rays {
    RayQueryRay { { 0.f, 0.f, 0.f }, 0.001f, { 0.f, 0.f, -1.f }, 100.f },
    RayQueryRay { { 2.f, 0.f, 0.f }, 0.001f, { 0.f, 0.f, -1.f }, 100.f },
  };
  hierro::BufferDesc ray_input_desc;
  ray_input_desc.size = sizeof(rays);
  ray_input_desc.usage = hierro::BufferUsage::eStorage;
  HIERRO_ASSIGN_OR_RETURN(auto ray_input, hierro::Buffer::create(*renderer, ray_input_desc));
  HIERRO_RETURN_IF_ERROR(ray_input->write(rays.data(), sizeof(rays)));
  hierro::BufferDesc output_desc;
  output_desc.size = 2 * sizeof(RayQueryHit);
  output_desc.usage = hierro::BufferUsage::eStorage;
  output_desc.host_visible = true;
  output_desc.host_random_access = true;
  HIERRO_ASSIGN_OR_RETURN(auto output, hierro::Buffer::create(*renderer, output_desc));

  auto vk_device = hierro::native::vulkan::device(*renderer);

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
    vk_device.createDescriptorSetLayout(vk::DescriptorSetLayoutCreateInfo().setBindings(bindings))
  );
  const std::array pool_sizes {
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
    vk::DescriptorPoolSize().setType(vk::DescriptorType::eStorageBuffer).setDescriptorCount(2),
  };
  VK_ASSIGN_OR_RETURN(
    auto descriptor_pool,
    vk_device.createDescriptorPool(
      vk::DescriptorPoolCreateInfo()
        .setFlags(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet)
        .setMaxSets(1)
        .setPoolSizes(pool_sizes)
    )
  );
  const std::array set_layouts { set_layout };
  VK_ASSIGN_OR_RETURN(
    auto descriptor_sets,
    vk_device.allocateDescriptorSets(
      vk::DescriptorSetAllocateInfo().setDescriptorPool(descriptor_pool).setSetLayouts(set_layouts)
    )
  );
  auto& descriptor_set = descriptor_sets.front();
  const std::array acceleration_structures {
    hierro::native::vulkan::acceleration_structure_handle(*tlas)
  };
  auto as_write_info = vk::WriteDescriptorSetAccelerationStructureKHR().setAccelerationStructures(
    acceleration_structures
  );
  auto ray_input_info = vk::DescriptorBufferInfo()
                          .setBuffer(hierro::native::vulkan::buffer(*ray_input))
                          .setOffset(0)
                          .setRange(vk::DeviceSize(ray_input->size()));
  auto output_info = vk::DescriptorBufferInfo()
                       .setBuffer(hierro::native::vulkan::buffer(*output))
                       .setOffset(0)
                       .setRange(vk::DeviceSize(output->size()));
  const std::array writes {
    vk::WriteDescriptorSet()
      .setPNext(&as_write_info)
      .setDstSet(descriptor_set)
      .setDstBinding(0)
      .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
    vk::WriteDescriptorSet()
      .setDstSet(descriptor_set)
      .setDstBinding(1)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setPBufferInfo(&ray_input_info),
    vk::WriteDescriptorSet()
      .setDstSet(descriptor_set)
      .setDstBinding(2)
      .setDescriptorType(vk::DescriptorType::eStorageBuffer)
      .setDescriptorCount(1)
      .setPBufferInfo(&output_info),
  };
  vk_device.updateDescriptorSets(writes, {});

  HIERRO_ASSIGN_OR_RETURN(auto shader_bytes, hierro::read_to_bytes("shaders/ray_query.spv"));
  HIERRO_ASSIGN_OR_RETURN(
    auto shader_module,
    hierro::native::vulkan::create_shader_module(*renderer, shader_bytes)
  );
  const std::array pipeline_set_layouts { set_layout };
  const std::array push_constant_ranges {
    vk::PushConstantRange()
      .setStageFlags(vk::ShaderStageFlagBits::eCompute)
      .setOffset(0)
      .setSize(sizeof(uint32_t)),
  };
  VK_ASSIGN_OR_RETURN(
    auto pipeline_layout,
    vk_device.createPipelineLayout(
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
    vk_device.createComputePipeline(
      nullptr,
      vk::ComputePipelineCreateInfo().setStage(shader_stage).setLayout(pipeline_layout)
    )
  );

  const auto raw_pipeline = pipeline;
  const auto raw_layout = pipeline_layout;
  const auto raw_descriptor_set = descriptor_set;
  auto* output_buffer = output.get();
  constexpr uint32_t ray_count = rays.size();
  auto& pass = renderer->graph().add_pass("inline_ray_query").compute();
  pass.on_execute(
    [raw_pipeline, raw_layout, raw_descriptor_set, output_buffer, ray_count](
      hierro::RenderContext& context
    ) -> hierro::Status {
      auto cmd = hierro::native::vulkan::command_buffer(context);
      cmd.bindPipeline(vk::PipelineBindPoint::eCompute, raw_pipeline);
      const std::array descriptor_sets { raw_descriptor_set };
      cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, raw_layout, 0, descriptor_sets, {});
      cmd.pushConstants(
        raw_layout,
        vk::ShaderStageFlagBits::eCompute,
        0,
        sizeof(ray_count),
        &ray_count
      );
      context.dispatch((ray_count + 63) / 64, 1, 1);
      return context.host_read(*output_buffer);
    }
  );
  HIERRO_RETURN_IF_ERROR(renderer->render_frame());
  HIERRO_RETURN_IF_ERROR(output->invalidate());

  const auto* result = reinterpret_cast<const RayQueryHit*>(output->mapped().data());
  const bool center_hit = result[0].hit != 0 && std::abs(result[0].distance - 3.f) < 1e-3f;
  const bool outside_miss = result[1].hit == 0;
  test::check(center_hit, "inline ray query returns the triangle hit and world distance");
  test::check(outside_miss, "inline ray query rejects a ray outside the triangle");

  vk_device.destroyPipeline(pipeline);
  vk_device.destroyPipelineLayout(pipeline_layout);
  vk_device.destroyDescriptorPool(descriptor_pool);
  vk_device.destroyDescriptorSetLayout(set_layout);
  return hierro::Ok();
}

} // namespace

int suite_ray_query() {
  HIERRO_EXIT_IF_ERROR(run());
  return 0;
}
