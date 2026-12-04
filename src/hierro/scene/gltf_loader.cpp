#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include "hierro/scene/gltf_loader.hpp"

#include "hierro/core/assets.hpp"
#include "hierro/core/world.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/vertex.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>

namespace hierro {
namespace {
  struct CgltfOwner {
    cgltf_data* value = nullptr;

    ~CgltfOwner() {
      if (this->value) {
        cgltf_free(this->value);
      }
    }
  };

  std::string cgltf_error(cgltf_result result) {
    switch (result) {
      case cgltf_result_success:
        return "success";
      case cgltf_result_data_too_short:
        return "data too short";
      case cgltf_result_unknown_format:
        return "unknown glTF format";
      case cgltf_result_invalid_json:
        return "invalid JSON";
      case cgltf_result_invalid_gltf:
        return "invalid glTF";
      case cgltf_result_invalid_options:
        return "invalid options";
      case cgltf_result_file_not_found:
        return "file not found";
      case cgltf_result_io_error:
        return "I/O error";
      case cgltf_result_out_of_memory:
        return "out of memory";
      case cgltf_result_legacy_gltf:
        return "legacy glTF 1.0 is not supported";
      default:
        return "unknown error";
    }
  }

  const cgltf_attribute*
  find_attribute(const cgltf_primitive& primitive, cgltf_attribute_type type, int index = 0) {
    for (cgltf_size i = 0; i < primitive.attributes_count; ++i) {
      const auto& attribute = primitive.attributes[i];
      if (attribute.type == type && attribute.index == index) {
        return &attribute;
      }
    }
    return nullptr;
  }

  int accessor_components(cgltf_type type) {
    switch (type) {
      case cgltf_type_scalar:
        return 1;
      case cgltf_type_vec2:
        return 2;
      case cgltf_type_vec3:
        return 3;
      case cgltf_type_vec4:
        return 4;
      case cgltf_type_mat2:
        return 4;
      case cgltf_type_mat3:
        return 9;
      case cgltf_type_mat4:
        return 16;
      default:
        return 0;
    }
  }
} // namespace

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix) {
  ASSIGN_OR_RETURN(
    RenderDevice * render,
    world.require_resource<RenderDevice>("load_gltf requires RenderPlugin")
  );
  auto& resources = render->resources();
  auto& material_assets = world.ensure_resource<Assets<StandardMaterial>>();

  cgltf_options options {};
  cgltf_data* raw_data = nullptr;
  const std::string path_string = path.string();
  const auto parse_result = cgltf_parse_file(&options, path_string.c_str(), &raw_data);
  if (parse_result != cgltf_result_success) {
    return hierro::IoError(
      "failed to parse glTF '" + path_string + "': " + cgltf_error(parse_result)
    );
  }
  CgltfOwner owner { raw_data };
  const auto load_result = cgltf_load_buffers(&options, raw_data, path_string.c_str());
  if (load_result != cgltf_result_success) {
    return hierro::IoError(
      "failed to load glTF buffers '" + path_string + "': " + cgltf_error(load_result)
    );
  }

  std::string prefix = name_prefix.empty() ? path.stem().string() : std::string(name_prefix);
  if (prefix.empty()) {
    prefix = "gltf";
  }
  const auto scoped_name = [&prefix](std::string_view base) {
    return prefix.empty() ? std::string(base) : prefix + "." + std::string(base);
  };

  LoadedGltf loaded;

  std::unordered_map<const cgltf_image*, TextureHandle> srgb_image_cache;
  std::unordered_map<const cgltf_image*, TextureHandle> linear_image_cache;
  std::unordered_map<const cgltf_material*, MaterialHandle> material_cache;

  const auto load_image =
    [&](const cgltf_image* image, bool srgb) -> hierro::StatusOr<TextureHandle> {
    if (!image) {
      return TextureHandle {};
    }
    auto& image_cache = srgb ? srgb_image_cache : linear_image_cache;
    if (const auto found = image_cache.find(image); found != image_cache.end()) {
      return found->second;
    }
    const auto index = static_cast<size_t>(image - raw_data->images);
    const auto name = scoped_name("image_" + std::to_string(index) + (srgb ? "_srgb" : "_linear"));
    hierro::StatusOr<TextureHandle> result =
      hierro::FailedPrecondition("glTF image has neither a URI nor a buffer view");
    if (image->buffer_view) {
      const auto* view = image->buffer_view;
      const auto* buffer = view->buffer;
      if (!buffer || !buffer->data) {
        return hierro::IoError("glTF image '" + name + "' has no decoded buffer data");
      }
      if (view->offset > buffer->size || view->size > buffer->size - view->offset) {
        return hierro::IoError("glTF image '" + name + "' buffer view is out of bounds");
      }
      const auto* bytes = static_cast<const uint8_t*>(buffer->data) + view->offset;
      result = resources.load_texture_memory(
        name,
        std::span<const uint8_t>(bytes, static_cast<size_t>(view->size)),
        srgb
      );
    } else if (image->uri && image->uri[0] != '\0') {
      result =
        resources.load_texture(name, path.parent_path() / std::filesystem::path(image->uri), srgb);
    }
    ASSIGN_OR_RETURN(auto handle, result);
    image_cache.emplace(image, handle);
    loaded.textures.push_back(handle);
    return handle;
  };

  const auto load_texture_view =
    [&](const cgltf_texture_view& view, bool srgb) -> hierro::StatusOr<TextureHandle> {
    if (!view.texture) {
      return TextureHandle {};
    }
    return load_image(view.texture->image, srgb);
  };

  loaded.materials.reserve(static_cast<size_t>(raw_data->materials_count));
  for (cgltf_size i = 0; i < raw_data->materials_count; ++i) {
    const auto& source = raw_data->materials[i];
    StandardMaterial material;
    if (source.has_pbr_metallic_roughness) {
      const auto& pbr = source.pbr_metallic_roughness;
      material.base_color = {
        pbr.base_color_factor[0],
        pbr.base_color_factor[1],
        pbr.base_color_factor[2],
        pbr.base_color_factor[3],
      };
      material.metallic = pbr.metallic_factor;
      material.roughness = pbr.roughness_factor;
      ASSIGN_OR_RETURN(material.albedo_texture, load_texture_view(pbr.base_color_texture, true));
      ASSIGN_OR_RETURN(
        material.metallic_roughness_texture,
        load_texture_view(pbr.metallic_roughness_texture, false)
      );
    } else {
      // glTF's default material is dielectric with roughness 1.0.
      material.roughness = 1.f;
    }
    material.emissive = {
      source.emissive_factor[0],
      source.emissive_factor[1],
      source.emissive_factor[2],
    };
    ASSIGN_OR_RETURN(material.normal_texture, load_texture_view(source.normal_texture, false));
    material.normal_scale = source.normal_texture.scale;
    if (source.alpha_mode == cgltf_alpha_mode_mask) {
      material.alpha_mode = AlphaMode::Mask;
      material.alpha_cutoff = std::max(source.alpha_cutoff, 0.001f);
    } else if (source.alpha_mode == cgltf_alpha_mode_blend) {
      material.alpha_mode = AlphaMode::Blend;
      material.alpha_cutoff = 0.f;
    } else {
      material.alpha_mode = AlphaMode::Opaque;
      material.alpha_cutoff = 0.f;
    }
    auto handle = material_assets.add(std::move(material));
    material_cache.emplace(&source, handle);
    loaded.materials.push_back(handle);
  }

  struct PrimitiveBinding {
    MeshHandle mesh;
    MaterialHandle material;
  };

  std::unordered_map<const cgltf_mesh*, std::vector<PrimitiveBinding>> mesh_bindings;

  for (cgltf_size mesh_index = 0; mesh_index < raw_data->meshes_count; ++mesh_index) {
    const auto& source_mesh = raw_data->meshes[mesh_index];
    auto& bindings = mesh_bindings[&source_mesh];
    for (cgltf_size primitive_index = 0; primitive_index < source_mesh.primitives_count;
         ++primitive_index) {
      const auto& primitive = source_mesh.primitives[primitive_index];
      if (primitive.type != cgltf_primitive_type_triangles) {
        continue;
      }
      const auto* position_attribute = find_attribute(primitive, cgltf_attribute_type_position);
      if (!position_attribute || !position_attribute->data) {
        continue;
      }
      const auto* position_accessor = position_attribute->data;
      const auto vertex_count = static_cast<size_t>(position_accessor->count);
      if (vertex_count == 0) {
        continue;
      }
      const auto* normal_attribute = find_attribute(primitive, cgltf_attribute_type_normal);
      const auto* tangent_attribute = find_attribute(primitive, cgltf_attribute_type_tangent);
      const auto* uv_attribute = find_attribute(primitive, cgltf_attribute_type_texcoord, 0);
      const auto* color_attribute = find_attribute(primitive, cgltf_attribute_type_color, 0);

      MeshData mesh;
      mesh.vertices.reserve(vertex_count);
      for (size_t i = 0; i < vertex_count; ++i) {
        float values[4] {};
        Vertex vertex;
        if (!cgltf_accessor_read_float(position_accessor, i, values, 3)) {
          return hierro::InvalidArgument("failed to read glTF POSITION accessor");
        }
        vertex.pos = { values[0], values[1], values[2] };
        if (normal_attribute && normal_attribute->data) {
          if (!cgltf_accessor_read_float(normal_attribute->data, i, values, 3)) {
            return hierro::InvalidArgument("failed to read glTF NORMAL accessor");
          }
          vertex.normal = { values[0], values[1], values[2] };
        }
        if (tangent_attribute && tangent_attribute->data) {
          if (!cgltf_accessor_read_float(tangent_attribute->data, i, values, 4)) {
            return hierro::InvalidArgument("failed to read glTF TANGENT accessor");
          }
          vertex.tangent = { values[0], values[1], values[2], values[3] };
        }
        if (uv_attribute && uv_attribute->data) {
          if (!cgltf_accessor_read_float(uv_attribute->data, i, values, 2)) {
            return hierro::InvalidArgument("failed to read glTF TEXCOORD_0 accessor");
          }
          vertex.tex_coord = { values[0], values[1] };
        }
        if (color_attribute && color_attribute->data) {
          const int components = accessor_components(color_attribute->data->type);
          if (
            components < 3
            || !cgltf_accessor_read_float(
              color_attribute->data,
              i,
              values,
              static_cast<cgltf_size>(components)
            )
          ) {
            return hierro::InvalidArgument("failed to read glTF COLOR_0 accessor");
          }
          vertex.color = { values[0], values[1], values[2] };
        }
        mesh.vertices.push_back(vertex);
      }

      if (primitive.indices) {
        const auto index_count = static_cast<size_t>(primitive.indices->count);
        mesh.indices.reserve(index_count);
        for (size_t i = 0; i < index_count; ++i) {
          const cgltf_size index = cgltf_accessor_read_index(primitive.indices, i);
          if (index >= vertex_count) {
            return hierro::InvalidArgument("glTF index accessor references a missing vertex");
          }
          mesh.indices.push_back(static_cast<uint32_t>(index));
        }
      } else {
        if (vertex_count > std::numeric_limits<uint32_t>::max()) {
          return hierro::ResourceExhausted("glTF mesh has too many vertices");
        }
        mesh.indices.resize(vertex_count);
        for (size_t i = 0; i < vertex_count; ++i) {
          mesh.indices[i] = static_cast<uint32_t>(i);
        }
      }
      if (mesh.indices.size() % 3 != 0) {
        return hierro::InvalidArgument(
          "glTF triangle primitive has a non-multiple-of-three index count"
        );
      }

      if (!normal_attribute || !normal_attribute->data) {
        for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
          Vertex& a = mesh.vertices[mesh.indices[i]];
          Vertex& b = mesh.vertices[mesh.indices[i + 1]];
          Vertex& c = mesh.vertices[mesh.indices[i + 2]];
          auto normal = glm::cross(b.pos - a.pos, c.pos - a.pos);
          const float length = glm::length(normal);
          normal = length > 0.f ? normal / length : glm::vec3(0.f, 0.f, 1.f);
          a.normal = normal;
          b.normal = normal;
          c.normal = normal;
        }
      }
      if (!tangent_attribute || !tangent_attribute->data) {
        compute_tangents(mesh);
      }

      const auto mesh_name =
        scoped_name("mesh_" + std::to_string(mesh_index) + "_" + std::to_string(primitive_index));
      ASSIGN_OR_RETURN(auto mesh_handle, resources.add_mesh(mesh_name, std::move(mesh)));
      MaterialHandle material;
      if (primitive.material) {
        if (
          const auto found = material_cache.find(primitive.material); found != material_cache.end()
        ) {
          material = found->second;
        }
      }
      bindings.push_back({ mesh_handle, material });
      loaded.meshes.push_back(mesh_handle);
    }
  }

  const auto root_name = prefix.empty() ? std::string("gltf_root") : prefix + "_root";
  loaded.root = world.spawn(Transform {}, Name { root_name });
  loaded.entities.push_back(loaded.root);

  std::function<void(const cgltf_node*, entt::entity, size_t)> import_node;
  import_node = [&](const cgltf_node* node, entt::entity parent, size_t node_index) {
    Transform transform;
    if (node->has_matrix) {
      glm::vec3 scale;
      glm::quat rotation;
      glm::vec3 translation;
      glm::vec3 skew;
      glm::vec4 perspective;
      const auto matrix = glm::make_mat4(node->matrix);
      if (glm::decompose(matrix, scale, rotation, translation, skew, perspective)) {
        transform.scale = scale;
        transform.rotation = rotation;
        transform.position = translation;
      }
    } else {
      transform.position = {
        node->translation[0],
        node->translation[1],
        node->translation[2],
      };
      // glTF stores quaternions in xyzw order while glm::quat's constructor is wxyz.
      transform.rotation =
        glm::quat(node->rotation[3], node->rotation[0], node->rotation[1], node->rotation[2]);
      transform.scale = { node->scale[0], node->scale[1], node->scale[2] };
    }

    const auto entity = world.spawn(transform, Parent { parent });
    const auto node_name = node->name && node->name[0] != '\0'
      ? std::string(node->name)
      : "node_" + std::to_string(node_index);
    world.registry().emplace<Name>(entity, Name { scoped_name(node_name) });
    loaded.entities.push_back(entity);

    if (node->mesh) {
      if (const auto found = mesh_bindings.find(node->mesh); found != mesh_bindings.end()) {
        const auto& bindings = found->second;
        if (bindings.size() == 1) {
          world.registry().emplace<MeshRenderer>(
            entity,
            MeshRenderer { bindings[0].mesh, {}, {}, true, bindings[0].material }
          );
        } else {
          for (size_t i = 0; i < bindings.size(); ++i) {
            const auto child = world.spawn(
              Transform {},
              Parent { entity },
              Name { scoped_name(node_name + "_primitive_" + std::to_string(i)) }
            );
            world.registry().emplace<MeshRenderer>(
              child,
              MeshRenderer { bindings[i].mesh, {}, {}, true, bindings[i].material }
            );
            loaded.entities.push_back(child);
          }
        }
      }
    }

    for (cgltf_size i = 0; i < node->children_count; ++i) {
      const auto* child = node->children[i];
      import_node(child, entity, static_cast<size_t>(child - raw_data->nodes));
    }
  };

  if (raw_data->scene) {
    for (cgltf_size i = 0; i < raw_data->scene->nodes_count; ++i) {
      const auto* node = raw_data->scene->nodes[i];
      import_node(node, loaded.root, static_cast<size_t>(node - raw_data->nodes));
    }
  } else {
    for (cgltf_size i = 0; i < raw_data->nodes_count; ++i) {
      const auto* node = &raw_data->nodes[i];
      if (!node->parent) {
        import_node(node, loaded.root, static_cast<size_t>(i));
      }
    }
  }

  return loaded;
}

} // namespace hierro
