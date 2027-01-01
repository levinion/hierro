#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/render/rhi/acceleration_structure.hpp"
#include "hierro/render/rhi/buffer.hpp"
#include "hierro/render/app/geometry.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hierro {
namespace {
  struct Bounds {
    glm::vec3 min { std::numeric_limits<float>::max() };
    glm::vec3 max { -std::numeric_limits<float>::max() };

    void include(const glm::vec3& point) {
      min = glm::min(min, point);
      max = glm::max(max, point);
    }

    void include(const Bounds& other) {
      if (other.valid()) {
        min = glm::min(min, other.min);
        max = glm::max(max, other.max);
      }
    }

    bool valid() const {
      return min.x <= max.x;
    }

    glm::vec3 centroid() const {
      return (min + max) * 0.5f;
    }

    glm::vec3 extent() const {
      return max - min;
    }
  };

  struct TriangleRef {
    uint32_t index = 0;
    Bounds bounds;
    glm::vec3 centroid { 0.f };
  };

  struct InstanceRef {
    uint32_t index = 0;
    Bounds bounds;
    glm::vec3 centroid { 0.f };
  };

  template<typename Ref>
  struct BuildResult {
    std::vector<BvhNode> nodes;
    std::vector<uint32_t> indices;
  };

  template<typename Ref>
  uint32_t largest_axis(const std::vector<Ref>& refs, uint32_t begin, uint32_t end) {
    Bounds centroids;
    for (uint32_t i = begin; i < end; ++i) {
      centroids.include(refs[i].centroid);
    }
    const glm::vec3 extent = centroids.extent();
    if (extent.x >= extent.y && extent.x >= extent.z) {
      return 0;
    }
    if (extent.y >= extent.z) {
      return 1;
    }
    return 2;
  }

  template<typename Ref>
  void build_bvh_node(
    std::vector<Ref>& refs,
    std::vector<BvhNode>& nodes,
    uint32_t node_index,
    uint32_t begin,
    uint32_t end
  ) {
    Bounds bounds;
    for (uint32_t i = begin; i < end; ++i) {
      bounds.include(refs[i].bounds);
    }
    BvhNode& node = nodes[node_index];
    node.aabb_min = bounds.min;
    node.aabb_max = bounds.max;
    node.tri_count = end - begin;
    node.left_or_first = begin;
    if (end - begin <= 4) {
      return;
    }

    const uint32_t axis = largest_axis(refs, begin, end);
    const uint32_t middle = begin + (end - begin) / 2;
    std::nth_element(
      refs.begin() + begin,
      refs.begin() + middle,
      refs.begin() + end,
      [axis](const Ref& a, const Ref& b) { return a.centroid[axis] < b.centroid[axis]; }
    );

    const uint32_t left = static_cast<uint32_t>(nodes.size());
    nodes.resize(nodes.size() + 2);
    nodes[node_index].tri_count = 0;
    nodes[node_index].left_or_first = left;
    build_bvh_node(refs, nodes, left, begin, middle);
    build_bvh_node(refs, nodes, left + 1, middle, end);
  }

  template<typename Ref>
  BuildResult<Ref> build_bvh(std::vector<Ref> refs) {
    BuildResult<Ref> result;
    if (refs.empty()) {
      return result;
    }
    result.nodes.reserve(refs.size() * 2);
    result.nodes.emplace_back();
    build_bvh_node(refs, result.nodes, 0, 0, static_cast<uint32_t>(refs.size()));
    result.indices.reserve(refs.size());
    for (const auto& ref : refs) {
      result.indices.push_back(ref.index);
    }
    return result;
  }

  Bounds transformed_bounds(const MeshBounds& bounds, const glm::mat4& transform) {
    Bounds result;
    if (!bounds.valid) {
      return result;
    }
    const std::array<glm::vec3, 8> corners {
      glm::vec3 { bounds.aabb_min.x, bounds.aabb_min.y, bounds.aabb_min.z },
      glm::vec3 { bounds.aabb_max.x, bounds.aabb_min.y, bounds.aabb_min.z },
      glm::vec3 { bounds.aabb_min.x, bounds.aabb_max.y, bounds.aabb_min.z },
      glm::vec3 { bounds.aabb_max.x, bounds.aabb_max.y, bounds.aabb_min.z },
      glm::vec3 { bounds.aabb_min.x, bounds.aabb_min.y, bounds.aabb_max.z },
      glm::vec3 { bounds.aabb_max.x, bounds.aabb_min.y, bounds.aabb_max.z },
      glm::vec3 { bounds.aabb_min.x, bounds.aabb_max.y, bounds.aabb_max.z },
      glm::vec3 { bounds.aabb_max.x, bounds.aabb_max.y, bounds.aabb_max.z },
    };
    for (const auto& corner : corners) {
      result.include(glm::vec3(transform * glm::vec4(corner, 1.f)));
    }
    return result;
  }

  void hash_bytes(uint64_t& hash, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
      hash ^= bytes[i];
      hash *= 1099511628211ull;
    }
  }

  template<typename T>
  void hash_value(uint64_t& hash, const T& value) {
    hash_bytes(hash, &value, sizeof(value));
  }

  void hash_draw_item(uint64_t& signature, const DrawItem& draw) {
    hash_bytes(signature, &draw.model, sizeof(draw.model));
    hash_value(signature, draw.mesh.verts);
    hash_value(signature, draw.mesh.indices);
    hash_value(signature, draw.mesh_handle.index);
    hash_value(signature, draw.mesh_handle.generation);
    hash_value(signature, draw.base_color);
    hash_value(signature, draw.metallic);
    hash_value(signature, draw.roughness);
    hash_value(signature, draw.emissive);
    hash_value(signature, draw.albedo.image);
    hash_value(signature, draw.albedo.sampler);
    hash_value(signature, draw.metallic_roughness.image);
    hash_value(signature, draw.metallic_roughness.sampler);
    hash_value(signature, draw.normal_map.image);
    hash_value(signature, draw.normal_map.sampler);
    hash_value(signature, draw.alpha_cutoff);
    hash_value(signature, draw.normal_scale);
  }

  hierro::StatusOr<std::unique_ptr<Buffer>>
  make_storage_buffer(Renderer& renderer, const void* data, size_t size) {
    if (size == 0 || !data) {
      return hierro::InvalidArgument("empty ray-tracing buffer");
    }
    BufferDesc desc;
    desc.size = size;
    desc.usage = BufferUsage::eStorage | BufferUsage::eDeviceAddress;
    desc.host_visible = true;
    HIERRO_ASSIGN_OR_RETURN(auto buffer, Buffer::create(renderer, desc));
    HIERRO_RETURN_IF_ERROR(buffer->write(data, size));
    return buffer;
  }

  struct SoftwareMesh {
    std::unique_ptr<Buffer> nodes;
    std::unique_ptr<Buffer> tri_indices;
    uint32_t triangle_count = 0;
  };

  RtInstanceGpuData build_rt_instance_gpu_data(
    const DrawItem& draw,
    const SoftwareMesh* software_mesh
  ) {
    RtInstanceGpuData gpu_instance;
    gpu_instance.model = draw.model;
    gpu_instance.inv_model = glm::inverse(draw.model);
    gpu_instance.normal_matrix = draw.normal_matrix;
    gpu_instance.base_color = draw.base_color;
    gpu_instance.emissive_alpha = glm::vec4(draw.emissive, draw.alpha_cutoff);
    gpu_instance.verts = draw.mesh.verts;
    gpu_instance.indices = draw.mesh.indices;
    if (software_mesh) {
      gpu_instance.blas_nodes = software_mesh->nodes ? software_mesh->nodes->address() : 0;
      gpu_instance.blas_tri_indices =
        software_mesh->tri_indices ? software_mesh->tri_indices->address() : 0;
    }
    gpu_instance.metallic = draw.metallic;
    gpu_instance.roughness = draw.roughness;
    gpu_instance.normal_scale = draw.normal_scale;
    gpu_instance.has_albedo = draw.albedo.image != UINT32_MAX ? 1u : 0u;
    gpu_instance.albedo_tex = draw.albedo.image;
    gpu_instance.albedo_samp = draw.albedo.sampler;
    gpu_instance.has_mr = draw.metallic_roughness.image != UINT32_MAX ? 1u : 0u;
    gpu_instance.mr_tex = draw.metallic_roughness.image;
    gpu_instance.mr_samp = draw.metallic_roughness.sampler;
    gpu_instance.has_normal = draw.normal_map.image != UINT32_MAX ? 1u : 0u;
    gpu_instance.normal_tex = draw.normal_map.image;
    gpu_instance.normal_samp = draw.normal_map.sampler;
    return gpu_instance;
  }

  InstanceRef build_instance_ref(uint32_t index, const DrawItem& draw) {
    InstanceRef ref;
    ref.index = index;
    ref.bounds = transformed_bounds(draw.local_bounds, draw.model);
    if (!ref.bounds.valid()) {
      ref.bounds.include(draw.world_sphere_center - glm::vec3(draw.world_sphere_radius));
      ref.bounds.include(draw.world_sphere_center + glm::vec3(draw.world_sphere_radius));
    }
    ref.centroid = ref.bounds.centroid();
    return ref;
  }

  struct TopLevel {
    std::unique_ptr<Buffer> nodes;
    std::unique_ptr<Buffer> instance_indices;
    std::unique_ptr<Buffer> instances;
  };
} // namespace

struct RayTracingScenePlugin::State {
  bool initialized = false;
  bool hardware_supported = false;
  bool hardware_active = false;
  uint64_t scene_signature = 0;
  uint32_t tlas_descriptor = UINT32_MAX;
  uint32_t instance_count = 0;
  uint32_t total_triangles = 0;
  TopLevel top;
  std::unique_ptr<AccelerationStructure> tlas;
  std::unordered_map<MeshHandle, std::unique_ptr<SoftwareMesh>> software_meshes;
  std::unordered_map<MeshHandle, std::unique_ptr<AccelerationStructure>> hardware_blas;

  hierro::StatusOr<SoftwareMesh*> ensure_software_mesh(
    Renderer& renderer,
    ResourceManager& resources,
    MeshHandle handle
  ) {
    if (auto found = this->software_meshes.find(handle); found != this->software_meshes.end()) {
      return found->second.get();
    }
    const auto* cpu = resources.cpu_geometry(handle);
    if (!cpu || cpu->indices.size() < 3 || cpu->positions.empty()) {
      return static_cast<SoftwareMesh*>(nullptr);
    }
    std::vector<TriangleRef> triangles;
    triangles.reserve(cpu->indices.size() / 3);
    for (uint32_t triangle = 0; triangle + 2 < cpu->indices.size(); triangle += 3) {
      const uint32_t a = cpu->indices[triangle];
      const uint32_t b = cpu->indices[triangle + 1];
      const uint32_t c = cpu->indices[triangle + 2];
      if (
        a >= cpu->positions.size() || b >= cpu->positions.size() || c >= cpu->positions.size()
      ) {
        continue;
      }
      TriangleRef ref;
      ref.index = triangle / 3;
      ref.bounds.include(cpu->positions[a]);
      ref.bounds.include(cpu->positions[b]);
      ref.bounds.include(cpu->positions[c]);
      ref.centroid = ref.bounds.centroid();
      triangles.push_back(ref);
    }
    if (triangles.empty()) {
      return static_cast<SoftwareMesh*>(nullptr);
    }
    auto built = build_bvh(std::move(triangles));
    auto software = std::make_unique<SoftwareMesh>();
    software->triangle_count = static_cast<uint32_t>(built.indices.size());
    if (!built.nodes.empty()) {
      HIERRO_ASSIGN_OR_RETURN(
        software->nodes,
        make_storage_buffer(renderer, built.nodes.data(), built.nodes.size() * sizeof(BvhNode))
      );
      HIERRO_ASSIGN_OR_RETURN(
        software->tri_indices,
        make_storage_buffer(
          renderer,
          built.indices.data(),
          built.indices.size() * sizeof(uint32_t)
        )
      );
    }
    SoftwareMesh* result = software.get();
    this->software_meshes.emplace(handle, std::move(software));
    return result;
  }

  const AccelerationStructure* ensure_hardware_blas(
    Renderer& renderer,
    ResourceManager& resources,
    MeshHandle handle
  ) {
    if (auto found = this->hardware_blas.find(handle); found != this->hardware_blas.end()) {
      return found->second.get();
    }
    auto* geometry = resources.get(handle);
    if (!geometry) {
      return nullptr;
    }
    auto blas = AccelerationStructure::build_bottom_level(renderer, *geometry);
    if (!blas) {
      return nullptr;
    }
    const AccelerationStructure* result = blas->get();
    this->hardware_blas.emplace(handle, std::move(*blas));
    return result;
  }

  hierro::Status rebuild_software_tlas(
    Renderer& renderer,
    const std::vector<RtInstanceGpuData>& instances,
    std::vector<InstanceRef> instance_refs,
    SceneRayTracingData& data
  ) {
    if (!instances.empty()) {
      HIERRO_ASSIGN_OR_RETURN(
        this->top.instances,
        make_storage_buffer(
          renderer,
          instances.data(),
          instances.size() * sizeof(RtInstanceGpuData)
        )
      );
      auto built = build_bvh(std::move(instance_refs));
      HIERRO_ASSIGN_OR_RETURN(
        this->top.nodes,
        make_storage_buffer(renderer, built.nodes.data(), built.nodes.size() * sizeof(BvhNode))
      );
      HIERRO_ASSIGN_OR_RETURN(
        this->top.instance_indices,
        make_storage_buffer(
          renderer,
          built.indices.data(),
          built.indices.size() * sizeof(uint32_t)
        )
      );
      data.tlas_nodes = this->top.nodes->address();
      data.tlas_instance_indices = this->top.instance_indices->address();
      data.instances_buffer = this->top.instances->address();
    } else {
      this->top = {};
      data.tlas_nodes = 0;
      data.tlas_instance_indices = 0;
      data.instances_buffer = 0;
    }
    return hierro::Ok();
  }

  hierro::Status rebuild_hardware_tlas(
    Renderer& renderer,
    const std::vector<RtInstanceGpuData>& instances,
    const std::vector<const AccelerationStructure*>& hardware_blas,
    bool& use_hardware,
    SceneRayTracingData& data
  ) {
    if (!use_hardware) {
      return hierro::Ok();
    }
    std::vector<RayTracingInstance> tlas_instances;
    tlas_instances.reserve(instances.size());
    for (uint32_t i = 0; i < instances.size(); ++i) {
      tlas_instances.push_back(
        RayTracingInstance {
          .transform = instances[i].model,
          .bottom_level = hardware_blas[i],
          .custom_index = i,
          .mask = 0xff,
        }
      );
    }
    auto built_tlas = AccelerationStructure::build_top_level(renderer, tlas_instances);
    if (!built_tlas) {
      this->hardware_active = false;
      data.active_backend = RayTraceBackend::Software;
      use_hardware = false;
      return hierro::Ok();
    }
    this->tlas = std::move(*built_tlas);
    if (this->tlas_descriptor == UINT32_MAX) {
      HIERRO_ASSIGN_OR_RETURN(
        this->tlas_descriptor,
        renderer.register_acceleration_structure(*this->tlas)
      );
    } else {
      HIERRO_RETURN_IF_ERROR(renderer.update_acceleration_structure(
        this->tlas_descriptor,
        *this->tlas
      ));
    }
    data.tlas_descriptor = this->tlas_descriptor;
    return hierro::Ok();
  }

  hierro::Status update_scene(World& world) {
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      return hierro::Ok();
    }
    const auto* draws = world.try_resource<FrameDraws>();
    if (!draws) {
      return hierro::Ok();
    }
    auto& renderer = render->get_renderer();
    auto& resources = render->resources();
    const auto& settings = world.resource<RayTraceSettings>();
    auto& data = world.ensure_resource<SceneRayTracingData>();

    const bool hardware_supported = renderer.ray_query_enabled();
    bool use_hardware =
      hardware_supported && settings.requested_backend != RayTraceBackend::Software;
    if (settings.requested_backend == RayTraceBackend::Hardware && !hardware_supported) {
      use_hardware = false;
    }

    uint64_t signature = 1469598103934665603ull;
    hash_value(signature, draws->items.size());
    hash_value(signature, static_cast<uint32_t>(settings.requested_backend));
    hash_value(signature, hardware_supported ? 1u : 0u);
    std::vector<RtInstanceGpuData> instances;
    std::vector<InstanceRef> instance_refs;
    instances.reserve(draws->items.size());
    instance_refs.reserve(draws->items.size());
    uint32_t total_triangles = 0;
    std::vector<const AccelerationStructure*> hardware_blas;

    for (uint32_t index = 0; index < draws->items.size(); ++index) {
      const auto& draw = draws->items[index];
      hash_draw_item(signature, draw);

      HIERRO_ASSIGN_OR_RETURN(
        SoftwareMesh* software_mesh,
        this->ensure_software_mesh(renderer, resources, draw.mesh_handle)
      );
      if (!software_mesh) {
        continue;
      }

      if (use_hardware) {
        const auto* blas =
          this->ensure_hardware_blas(renderer, resources, draw.mesh_handle);
        if (!blas) {
          use_hardware = false;
        } else {
          hardware_blas.push_back(blas);
        }
      }

      const RtInstanceGpuData gpu_instance =
        build_rt_instance_gpu_data(draw, software_mesh);
      if (software_mesh) {
        total_triangles += software_mesh->triangle_count;
      }
      instances.push_back(gpu_instance);
      instance_refs.push_back(build_instance_ref(index, draw));
    }

    if (!use_hardware) {
      hardware_blas.clear();
    }

    this->hardware_supported = hardware_supported;
    this->hardware_active = use_hardware;
    data.hardware_supported = hardware_supported;
    data.active_backend = use_hardware ? RayTraceBackend::Hardware : RayTraceBackend::Software;
    data.instance_count = static_cast<uint32_t>(instances.size());
    data.total_triangles = total_triangles;

    if (this->scene_signature != signature || !this->initialized) {
      this->initialized = true;
      this->scene_signature = signature;
      this->instance_count = static_cast<uint32_t>(instances.size());
      this->total_triangles = total_triangles;

      HIERRO_RETURN_IF_ERROR(this->rebuild_software_tlas(
        renderer,
        instances,
        std::move(instance_refs),
        data
      ));
      if (use_hardware) {
        HIERRO_RETURN_IF_ERROR(this->rebuild_hardware_tlas(
          renderer,
          instances,
          hardware_blas,
          use_hardware,
          data
        ));
      }
    } else {
      data.tlas_nodes = this->top.nodes ? this->top.nodes->address() : 0;
      data.tlas_instance_indices =
        this->top.instance_indices ? this->top.instance_indices->address() : 0;
      data.instances_buffer =
        this->top.instances ? this->top.instances->address() : 0;
      if (use_hardware && this->tlas_descriptor != UINT32_MAX) {
        data.tlas_descriptor = this->tlas_descriptor;
      }
    }
    if (!use_hardware) {
      data.tlas_descriptor = UINT32_MAX;
    }
    return hierro::Ok();
  }
};

RayTracingScenePlugin::RayTracingScenePlugin() : state_(std::make_unique<State>()) {}

RayTracingScenePlugin::~RayTracingScenePlugin() = default;

std::string_view RayTracingScenePlugin::name() const {
  return "ray_tracing_scene";
}

std::vector<PluginId> RayTracingScenePlugin::requires_plugins() const {
  return { plugin_id<RenderPlugin>(), plugin_id<ScenePlugin>() };
}

hierro::Status RayTracingScenePlugin::build(App& app) {
  app.world().ensure_resource<SceneRayTracingData>();
  app.world().ensure_resource<RayTraceSettings>();

  app.add_system(Stage::RenderExtract, [this](World& world) -> hierro::Status {
    return this->state_->update_scene(world);
  });
  return hierro::Ok();
}

} // namespace hierro
