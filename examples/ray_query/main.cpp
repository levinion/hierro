#include <hierro/hierro.hpp>
#include <hierro/native/vulkan.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Headless Cornell-box direct lighting: hardware ray queries handle camera rays
// and 16 area-light visibility samples; the ceiling panel is the actual emitter.
namespace {

template<typename T>
hierro::StatusOr<T> unwrap_vk(vk::ResultValue<T>&& result, std::string_view operation) {
  if (result.result != vk::Result::eSuccess) {
    return hierro::DeviceError(std::string(operation) + ": " + vk::to_string(result.result));
  }
  return std::move(result.value);
}

#define HIERRO_ASSIGN_VK_OR_RETURN(lhs, expression) \
  ASSIGN_OR_RETURN(lhs, unwrap_vk((expression), #expression))

struct alignas(16) RayParams {
  hierro::GpuAddress vertices;
  hierro::GpuAddress indices;
  std::array<uint32_t, 4> extent;
  std::array<float, 4> origin;
  std::array<float, 4> right;
  std::array<float, 4> up;
  std::array<float, 4> forward;
  std::array<float, 4> camera; // tan-half-FOV, aspect, max ray distance, unused
  std::array<float, 4> light; // area-light center and emitted radiance
};

static_assert(sizeof(RayParams) == 128);

constexpr uint32_t kWidth = 720;
constexpr uint32_t kHeight = 720;

void add_quad(
  hierro::MeshData& mesh,
  const glm::vec3& a,
  const glm::vec3& b,
  const glm::vec3& c,
  const glm::vec3& d,
  const glm::vec3& color
) {
  const uint32_t first = uint32_t(mesh.vertices.size());
  for (const auto& position : { a, b, c, d }) {
    mesh.vertices.push_back({ position, color, glm::vec2(0.f) });
  }
  mesh.indices.insert(
    mesh.indices.end(),
    { first, first + 1, first + 2, first, first + 2, first + 3 }
  );
}

void add_box(
  hierro::MeshData& mesh,
  const glm::vec3& lo,
  const glm::vec3& hi,
  const glm::vec3& color,
  float rotation_degrees = 0.f,
  glm::vec3 front_color = glm::vec3(-1.f),
  glm::vec3 top_color = glm::vec3(-1.f)
) {
  const size_t first_vertex = mesh.vertices.size();
  const float x0 = lo.x, y0 = lo.y, z0 = lo.z;
  const float x1 = hi.x, y1 = hi.y, z1 = hi.z;
  const glm::vec3 top_albedo = top_color.x < 0.f ? color : top_color;
  add_quad(mesh, { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 }, top_albedo);
  add_quad(mesh, { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y0, z0 }, color);
  const glm::vec3 front_albedo = front_color.x < 0.f ? color : front_color;
  add_quad(mesh, { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 }, front_albedo);
  add_quad(mesh, { x0, y1, z0 }, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 }, color);
  const glm::vec3 red_bounce = color * glm::vec3(1.55f, 1.0f, 0.9f);
  const glm::vec3 green_bounce = color * glm::vec3(1.0f, 2.3f, 0.7f);
  add_quad(mesh, { x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 }, red_bounce);
  add_quad(mesh, { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 }, green_bounce);

  const float angle = rotation_degrees * 0.01745329252f;
  const float c = std::cos(angle), s = std::sin(angle);
  const glm::vec3 center = (lo + hi) * 0.5f;
  for (size_t i = first_vertex; i < mesh.vertices.size(); ++i) {
    glm::vec3 offset = mesh.vertices[i].pos - center;
    mesh.vertices[i].pos =
      center + glm::vec3(c * offset.x - s * offset.y, s * offset.x + c * offset.y, offset.z);
  }
}

hierro::MeshData make_scene() {
  hierro::MeshData mesh;
  const glm::vec3 floor_color(0.98f, 0.94f, 0.9f);
  const glm::vec3 wall_color(0.83f);
  const glm::vec3 ceiling_color(0.76f);
  add_quad(mesh, { -1.5f, -2, 0 }, { 1.5f, -2, 0 }, { 1.5f, 2, 0 }, { -1.5f, 2, 0 }, floor_color);
  add_quad(mesh, { -1.5f, 2, 0 }, { 1.5f, 2, 0 }, { 1.5f, 2, 3 }, { -1.5f, 2, 3 }, wall_color);
  add_quad(mesh, { -1.5f, -2, 3 }, { -1.5f, 2, 3 }, { 1.5f, 2, 3 }, { 1.5f, -2, 3 }, ceiling_color);
  add_quad(
    mesh,
    { -1.5f, -2, 0 },
    { -1.5f, 2, 0 },
    { -1.5f, 2, 3 },
    { -1.5f, -2, 3 },
    { 0.75f, 0.07f, 0.05f }
  );
  add_quad(
    mesh,
    { 1.5f, -2, 0 },
    { 1.5f, -2, 3 },
    { 1.5f, 2, 3 },
    { 1.5f, 2, 0 },
    { 0.14f, 0.52f, 0.08f }
  );
  // Yaw exposes the red and green wall-facing sides, as in the reference setup.
  add_box(
    mesh,
    { -1.02f, 1.4f, 0.f },
    { -0.03f, 2.0f, 1.96f },
    { 0.52f, 0.52f, 0.52f },
    26.f,
    { 0.23f, 0.23f, 0.18f }
  );
  add_box(
    mesh,
    { 0.005f, 0.6f, 0.f },
    { 1.035f, 1.3f, 1.0f },
    { 0.72f, 0.72f, 0.72f },
    -18.f,
    { 0.9f, 0.59f, 0.52f },
    { 1.3f, 1.3f, 1.3f }
  );
  return mesh;
}

hierro::MeshData make_light_marker() {
  hierro::MeshData mesh;
  add_box(mesh, { -0.25f, -0.14f, 2.9f }, { 0.25f, 0.14f, 2.96f }, glm::vec3(1.f));
  return mesh;
}

hierro::Status write_ppm(const std::vector<float>& rgba) {
  if (rgba.size() != size_t(kWidth) * kHeight * 4) {
    return hierro::InvalidArgument("ray_query: readback pixel count does not match the image");
  }
  std::ofstream file("ray_query.ppm", std::ios::binary);
  if (!file) {
    return hierro::IoError("ray_query: cannot open ray_query.ppm for writing");
  }
  file << "P6\n" << kWidth << ' ' << kHeight << "\n255\n";
  for (size_t pixel = 0; pixel < size_t(kWidth) * kHeight; ++pixel) {
    std::array<uint8_t, 3> rgb {};
    for (size_t channel = 0; channel < rgb.size(); ++channel) {
      const float value = std::clamp(rgba[pixel * 4 + channel], 0.f, 1.f);
      rgb[channel] = uint8_t(std::lround(value * 255.f));
    }
    file.write(reinterpret_cast<const char*>(rgb.data()), rgb.size());
  }
  if (!file) {
    return hierro::IoError("ray_query: failed while writing ray_query.ppm");
  }
  return hierro::Ok();
}

struct RayQueryState {
  vk::Device device = nullptr;
  std::unique_ptr<hierro::Geometry> geometry;
  std::unique_ptr<hierro::Geometry> light_geometry;
  std::unique_ptr<hierro::AccelerationStructure> room_blas;
  std::unique_ptr<hierro::AccelerationStructure> light_blas;
  std::unique_ptr<hierro::AccelerationStructure> tlas;
  vk::DescriptorSetLayout descriptor_set_layout = nullptr;
  vk::DescriptorPool descriptor_pool = nullptr;
  vk::PipelineLayout pipeline_layout = nullptr;
  vk::Pipeline pipeline = nullptr;
  vk::DescriptorSet descriptor_set = nullptr;
  hierro::ImageId output = hierro::INVALID_IMAGE_ID;
  hierro::MeshAddress geometry_address;

  ~RayQueryState() {
    if (!this->device) {
      return;
    }
    if (this->pipeline) {
      this->device.destroyPipeline(this->pipeline);
    }
    if (this->pipeline_layout) {
      this->device.destroyPipelineLayout(this->pipeline_layout);
    }
    if (this->descriptor_pool) {
      this->device.destroyDescriptorPool(this->descriptor_pool);
    }
    if (this->descriptor_set_layout) {
      this->device.destroyDescriptorSetLayout(this->descriptor_set_layout);
    }
  }

  RayQueryState() = default;
  RayQueryState(const RayQueryState&) = delete;
  RayQueryState& operator=(const RayQueryState&) = delete;
};

hierro::Status setup_ray_query(RayQueryState& state, hierro::World& world) {
  auto* render = world.try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::FailedPrecondition("ray_query example requires RenderPlugin");
  }
  auto& renderer = render->get_renderer();
  state.device = hierro::native::vulkan::device(renderer);
  if (!hierro::native::vulkan::ray_query_enabled(renderer)) {
    return hierro::Unsupported(
      "ray_query example requires VK_KHR_acceleration_structure and VK_KHR_ray_query"
    );
  }
  const auto vk_device = state.device;

  ASSIGN_OR_RETURN(auto geometry, renderer.create_geometry(make_scene()));
  ASSIGN_OR_RETURN(auto light_geometry, renderer.create_geometry(make_light_marker()));
  state.geometry = std::make_unique<hierro::Geometry>(std::move(geometry));
  state.light_geometry = std::make_unique<hierro::Geometry>(std::move(light_geometry));
  state.geometry_address = state.geometry->address();

  ASSIGN_OR_RETURN(
    state.room_blas,
    hierro::AccelerationStructure::build_bottom_level(renderer, *state.geometry)
  );
  ASSIGN_OR_RETURN(
    state.light_blas,
    hierro::AccelerationStructure::build_bottom_level(renderer, *state.light_geometry)
  );
  const std::array instances {
    hierro::RayTracingInstance { .bottom_level = state.room_blas.get(), .mask = 0x1 },
    hierro::RayTracingInstance {
      .bottom_level = state.light_blas.get(),
      .custom_index = 1,
      .mask = 0x2,
    },
  };
  ASSIGN_OR_RETURN(state.tlas, hierro::AccelerationStructure::build_top_level(renderer, instances));

  const std::array bindings {
    vk::DescriptorSetLayoutBinding()
      .setBinding(0)
      .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eCompute),
    vk::DescriptorSetLayoutBinding()
      .setBinding(1)
      .setDescriptorType(vk::DescriptorType::eStorageImage)
      .setDescriptorCount(1)
      .setStageFlags(vk::ShaderStageFlagBits::eCompute),
  };
  HIERRO_ASSIGN_VK_OR_RETURN(
    state.descriptor_set_layout,
    vk_device.createDescriptorSetLayout(vk::DescriptorSetLayoutCreateInfo().setBindings(bindings))
  );
  const std::array pool_sizes {
    vk::DescriptorPoolSize()
      .setType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
    vk::DescriptorPoolSize().setType(vk::DescriptorType::eStorageImage).setDescriptorCount(1),
  };
  HIERRO_ASSIGN_VK_OR_RETURN(
    state.descriptor_pool,
    vk_device.createDescriptorPool(
      vk::DescriptorPoolCreateInfo()
        .setFlags(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet)
        .setMaxSets(1)
        .setPoolSizes(pool_sizes)
    )
  );
  const std::array set_layouts { state.descriptor_set_layout };
  HIERRO_ASSIGN_VK_OR_RETURN(
    auto descriptor_sets,
    vk_device.allocateDescriptorSets(
      vk::DescriptorSetAllocateInfo()
        .setDescriptorPool(state.descriptor_pool)
        .setSetLayouts(set_layouts)
    )
  );
  state.descriptor_set = descriptor_sets.front();
  const std::array acceleration_structures { state.tlas->handle() };
  auto acceleration_info =
    vk::WriteDescriptorSetAccelerationStructureKHR().setAccelerationStructures(
      acceleration_structures
    );
  const std::array acceleration_write {
    vk::WriteDescriptorSet()
      .setPNext(&acceleration_info)
      .setDstSet(state.descriptor_set)
      .setDstBinding(0)
      .setDescriptorType(vk::DescriptorType::eAccelerationStructureKHR)
      .setDescriptorCount(1),
  };
  vk_device.updateDescriptorSets(acceleration_write, {});

  ASSIGN_OR_RETURN(auto shader_bytes, hierro::read_to_bytes("shaders/ray_query_example.spv"));
  ASSIGN_OR_RETURN(
    auto shader_module,
    hierro::native::vulkan::create_shader_module(renderer, shader_bytes)
  );
  const std::array pipeline_set_layouts { state.descriptor_set_layout };
  const std::array push_ranges {
    vk::PushConstantRange()
      .setStageFlags(vk::ShaderStageFlagBits::eCompute)
      .setOffset(0)
      .setSize(sizeof(RayParams)),
  };
  HIERRO_ASSIGN_VK_OR_RETURN(
    state.pipeline_layout,
    vk_device.createPipelineLayout(
      vk::PipelineLayoutCreateInfo()
        .setSetLayouts(pipeline_set_layouts)
        .setPushConstantRanges(push_ranges)
    )
  );
  auto shader_stage = vk::PipelineShaderStageCreateInfo()
                        .setStage(vk::ShaderStageFlagBits::eCompute)
                        .setModule(*shader_module)
                        .setPName("compMain");
  HIERRO_ASSIGN_VK_OR_RETURN(
    state.pipeline,
    vk_device.createComputePipeline(
      nullptr,
      vk::ComputePipelineCreateInfo().setStage(shader_stage).setLayout(state.pipeline_layout)
    )
  );

  state.output =
    renderer.graph().add_storage_target(hierro::Format::eR32G32B32A32F, { kWidth, kHeight });
  auto& trace = renderer.graph().add_pass("hardware_ray_query").write(state.output).compute();
  trace.on_execute([&state](hierro::RenderContext& context) -> hierro::Status {
    const auto vk_device = state.device;
    ASSIGN_OR_RETURN(auto target_view, hierro::native::vulkan::image_view(context, state.output));
    auto image_info =
      vk::DescriptorImageInfo().setImageView(target_view).setImageLayout(vk::ImageLayout::eGeneral);
    const std::array image_writes {
      vk::WriteDescriptorSet()
        .setDstSet(state.descriptor_set)
        .setDstBinding(1)
        .setDescriptorType(vk::DescriptorType::eStorageImage)
        .setDescriptorCount(1)
        .setPImageInfo(&image_info),
    };
    vk_device.updateDescriptorSets(image_writes, {});

    const glm::vec3 eye(0.f, -3.5f, 2.35f);
    const glm::vec3 target_point(0.f, 0.f, 1.85f);
    const glm::vec3 world_up(0.f, 0.f, 1.f);
    const glm::vec3 forward = glm::normalize(target_point - eye);
    const glm::vec3 right = glm::normalize(glm::cross(forward, world_up));
    const glm::vec3 up = glm::normalize(glm::cross(right, forward));
    constexpr float fov = glm::radians(45.f);
    const float aspect = float(context.extent().width) / float(context.extent().height);
    const RayParams params {
      .vertices = state.geometry_address.verts,
      .indices = state.geometry_address.indices,
      .extent = { context.extent().width, context.extent().height, 0, 0 },
      .origin = { eye.x, eye.y, eye.z, 0.f },
      .right = { right.x, right.y, right.z, 0.f },
      .up = { up.x, up.y, up.z, 0.f },
      .forward = { forward.x, forward.y, forward.z, 0.f },
      .camera = { std::tan(fov * 0.5f), aspect, 20.f, 0.f },
      .light = { 0.f, 1.0f, 2.9f, 210.f },
    };

    auto cmd = hierro::native::vulkan::command_buffer(context);
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, state.pipeline);
    const std::array descriptor_sets { state.descriptor_set };
    cmd.bindDescriptorSets(
      vk::PipelineBindPoint::eCompute,
      state.pipeline_layout,
      0,
      descriptor_sets,
      {}
    );
    cmd.pushConstants(
      state.pipeline_layout,
      vk::ShaderStageFlagBits::eCompute,
      0,
      sizeof(params),
      &params
    );
    context.dispatch((context.extent().width + 7) / 8, (context.extent().height + 7) / 8, 1);
    return hierro::Ok();
  });
  return hierro::Ok();
}

hierro::Status run() {
  hierro::App app;
  app.add_plugin<hierro::TimePlugin>();
  app.add_plugin<hierro::RenderPlugin>(
    hierro::CanvasSpec::offscreen(kWidth, kHeight, hierro::Format::eR8G8B8A8Unorm)
  );

  RayQueryState state;
  app.add_system(hierro::Stage::Startup, [&state](hierro::World& world) -> hierro::Status {
    return setup_ray_query(state, world);
  });
  RETURN_IF_ERROR(app.update());

  auto* render = app.world().try_resource<hierro::RenderDevice>();
  if (!render) {
    return hierro::Internal("ray_query example has no RenderDevice");
  }
  ASSIGN_OR_RETURN(auto pixels, render->get_renderer().readback<float>(state.output));
  return write_ppm(pixels);
}

} // namespace

int main() {
  EXIT_IF_ERROR(run());
}
