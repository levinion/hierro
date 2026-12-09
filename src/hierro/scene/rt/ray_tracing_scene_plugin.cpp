#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/render/acceleration_structure.hpp"
#include "hierro/render/buffer.hpp"
#include "hierro/render/geometry.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/extract.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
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
  Bounds ref_bounds(const Ref& ref) {
    return ref.bounds;
  }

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
  BuildResult<Ref> build_bvh(std::vector<Ref> refs) {
    BuildResult<Ref> result;
    if (refs.empty()) {
      return result;
    }
    result.nodes.reserve(refs.size() * 2);
    result.nodes.emplace_back();

    std::function<void(uint32_t, uint32_t, uint32_t)> build_node =
      [&](uint32_t node_index, uint32_t begin, uint32_t end) {
        Bounds bounds;
        for (uint32_t i = begin; i < end; ++i) {
          bounds.include(refs[i].bounds);
        }
        BvhNode& node = result.nodes[node_index];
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

        const uint32_t left = static_cast<uint32_t>(result.nodes.size());
        result.nodes.resize(result.nodes.size() + 2);
        result.nodes[node_index].tri_count = 0;
        result.nodes[node_index].left_or_first = left;
        build_node(left, begin, middle);
        build_node(left + 1, middle, end);
      };

    build_node(0, 0, static_cast<uint32_t>(refs.size()));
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

      SoftwareMesh* software_mesh = nullptr;
      auto software_found = this->state_->software_meshes.find(draw.mesh_handle);
      if (software_found == this->state_->software_meshes.end()) {
        const auto* cpu = resources.cpu_geometry(draw.mesh_handle);
        if (!cpu || cpu->indices.size() < 3 || cpu->positions.empty()) {
          continue;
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
          continue;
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
        software_mesh = software.get();
        this->state_->software_meshes.emplace(draw.mesh_handle, std::move(software));
      } else {
        software_mesh = software_found->second.get();
      }

      if (use_hardware) {
        auto found = this->state_->hardware_blas.find(draw.mesh_handle);
        if (found == this->state_->hardware_blas.end()) {
          auto* geometry = resources.get(draw.mesh_handle);
          if (!geometry) {
            use_hardware = false;
          } else {
            auto blas = AccelerationStructure::build_bottom_level(renderer, *geometry);
            if (!blas) {
              use_hardware = false;
            } else {
              hardware_blas.push_back(blas->get());
              this->state_->hardware_blas.emplace(draw.mesh_handle, std::move(*blas));
            }
          }
        } else {
          hardware_blas.push_back(found->second.get());
        }
      }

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
        total_triangles += software_mesh->triangle_count;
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
      instances.push_back(gpu_instance);

      InstanceRef ref;
      ref.index = index;
      ref.bounds = transformed_bounds(draw.local_bounds, draw.model);
      if (!ref.bounds.valid()) {
        ref.bounds.include(draw.world_sphere_center - glm::vec3(draw.world_sphere_radius));
        ref.bounds.include(draw.world_sphere_center + glm::vec3(draw.world_sphere_radius));
      }
      ref.centroid = ref.bounds.centroid();
      instance_refs.push_back(ref);
    }

    if (!use_hardware) {
      hardware_blas.clear();
    }

    this->state_->hardware_supported = hardware_supported;
    this->state_->hardware_active = use_hardware;
    data.hardware_supported = hardware_supported;
    data.active_backend = use_hardware ? RayTraceBackend::Hardware : RayTraceBackend::Software;
    data.instance_count = static_cast<uint32_t>(instances.size());
    data.total_triangles = total_triangles;

    if (this->state_->scene_signature != signature || !this->state_->initialized) {
      this->state_->initialized = true;
      this->state_->scene_signature = signature;
      this->state_->instance_count = static_cast<uint32_t>(instances.size());
      this->state_->total_triangles = total_triangles;

      if (!instances.empty()) {
        HIERRO_ASSIGN_OR_RETURN(
          this->state_->top.instances,
          make_storage_buffer(
            renderer,
            instances.data(),
            instances.size() * sizeof(RtInstanceGpuData)
          )
        );
        auto built = build_bvh(std::move(instance_refs));
        HIERRO_ASSIGN_OR_RETURN(
          this->state_->top.nodes,
          make_storage_buffer(renderer, built.nodes.data(), built.nodes.size() * sizeof(BvhNode))
        );
        HIERRO_ASSIGN_OR_RETURN(
          this->state_->top.instance_indices,
          make_storage_buffer(
            renderer,
            built.indices.data(),
            built.indices.size() * sizeof(uint32_t)
          )
        );
        data.tlas_nodes = this->state_->top.nodes->address();
        data.tlas_instance_indices = this->state_->top.instance_indices->address();
        data.instances_buffer = this->state_->top.instances->address();
      } else {
        this->state_->top = {};
        data.tlas_nodes = 0;
        data.tlas_instance_indices = 0;
        data.instances_buffer = 0;
      }

      if (use_hardware) {
        std::vector<RayTracingInstance> tlas_instances;
        tlas_instances.reserve(draws->items.size());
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
          this->state_->hardware_active = false;
          data.active_backend = RayTraceBackend::Software;
          use_hardware = false;
        } else {
          this->state_->tlas = std::move(*built_tlas);
          if (this->state_->tlas_descriptor == UINT32_MAX) {
            HIERRO_ASSIGN_OR_RETURN(
              this->state_->tlas_descriptor,
              renderer.register_acceleration_structure(*this->state_->tlas)
            );
          } else {
            HIERRO_RETURN_IF_ERROR(renderer.update_acceleration_structure(
              this->state_->tlas_descriptor,
              *this->state_->tlas
            ));
          }
          data.tlas_descriptor = this->state_->tlas_descriptor;
        }
      }
    } else {
      data.tlas_nodes = this->state_->top.nodes ? this->state_->top.nodes->address() : 0;
      data.tlas_instance_indices =
        this->state_->top.instance_indices ? this->state_->top.instance_indices->address() : 0;
      data.instances_buffer =
        this->state_->top.instances ? this->state_->top.instances->address() : 0;
      if (use_hardware && this->state_->tlas_descriptor != UINT32_MAX) {
        data.tlas_descriptor = this->state_->tlas_descriptor;
      }
    }
    if (!use_hardware) {
      data.tlas_descriptor = UINT32_MAX;
    }
    return hierro::Ok();
  });
  return hierro::Ok();
}

} // namespace hierro
