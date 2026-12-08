#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include "hierro/scene/gltf_loader.hpp"

#include "hierro/core/assets.hpp"
#include "hierro/core/world.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/render/resource_manager.hpp"
#include "hierro/render/texture.hpp"
#include "hierro/render/texture_asset.hpp"
#include "hierro/render/vertex.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <stb_image.h>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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

  struct StbiOwner {
    stbi_uc* value = nullptr;

    ~StbiOwner() {
      if (this->value) {
        stbi_image_free(this->value);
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

hierro::StatusOr<ParsedGltf> parse_gltf_cpu(const std::filesystem::path& path) {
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

  ParsedGltf parsed;
  parsed.source_path = path;
  parsed.default_prefix = path.stem().string();
  if (parsed.default_prefix.empty()) {
    parsed.default_prefix = "gltf";
  }
  parsed.images.resize(static_cast<size_t>(raw_data->images_count));

  const auto decode_image = [&](const cgltf_image* image) -> hierro::StatusOr<uint32_t> {
    if (!image) {
      return hierro::InvalidArgument("glTF texture has no image");
    }
    const auto index = static_cast<size_t>(image - raw_data->images);
    if (index >= parsed.images.size()) {
      return hierro::Internal("glTF image index is out of range");
    }
    if (parsed.images[index].valid()) {
      return static_cast<uint32_t>(index);
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    StbiOwner pixels;
    const auto image_name = "image_" + std::to_string(index);
    if (image->buffer_view) {
      const auto* view = image->buffer_view;
      const auto* buffer = view->buffer;
      if (!buffer || !buffer->data) {
        return hierro::IoError("glTF " + image_name + " has no decoded buffer data");
      }
      if (view->offset > buffer->size || view->size > buffer->size - view->offset) {
        return hierro::IoError("glTF " + image_name + " buffer view is out of bounds");
      }
      if (view->size > size_t(std::numeric_limits<int>::max())) {
        return hierro::ResourceExhausted("glTF " + image_name + " is too large");
      }
      const auto* bytes = static_cast<const uint8_t*>(buffer->data) + view->offset;
      pixels.value = stbi_load_from_memory(
        bytes,
        static_cast<int>(view->size),
        &width,
        &height,
        &channels,
        STBI_rgb_alpha
      );
    } else if (image->uri && image->uri[0] != '\0') {
      const auto image_path = path.parent_path() / std::filesystem::path(image->uri);
      pixels.value =
        stbi_load(image_path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
    } else {
      return hierro::IoError("glTF " + image_name + " has neither a URI nor a buffer view");
    }

    if (!pixels.value || width <= 0 || height <= 0) {
      return hierro::IoError(
        "failed to decode glTF " + image_name + ": "
        + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
      );
    }
    const auto pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    ParsedImage decoded;
    decoded.width = static_cast<uint32_t>(width);
    decoded.height = static_cast<uint32_t>(height);
    decoded.rgba.assign(pixels.value, pixels.value + pixel_count);
    parsed.images[index] = std::move(decoded);
    return static_cast<uint32_t>(index);
  };

  const auto parse_texture =
    [&](const cgltf_texture_view& view, bool srgb) -> hierro::StatusOr<ParsedTextureRef> {
    if (!view.texture || !view.texture->image) {
      return ParsedTextureRef {};
    }
    ASSIGN_OR_RETURN(auto image_index, decode_image(view.texture->image));
    return ParsedTextureRef { image_index, srgb };
  };

  parsed.materials.reserve(static_cast<size_t>(raw_data->materials_count));
  for (cgltf_size i = 0; i < raw_data->materials_count; ++i) {
    const auto& source = raw_data->materials[i];
    ParsedMaterial material;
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
      ASSIGN_OR_RETURN(material.albedo, parse_texture(pbr.base_color_texture, true));
      ASSIGN_OR_RETURN(
        material.metallic_roughness,
        parse_texture(pbr.metallic_roughness_texture, false)
      );
    } else {
      material.roughness = 1.f;
    }
    material.emissive = {
      source.emissive_factor[0],
      source.emissive_factor[1],
      source.emissive_factor[2],
    };
    ASSIGN_OR_RETURN(material.normal, parse_texture(source.normal_texture, false));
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
    parsed.materials.push_back(std::move(material));
  }

  const auto default_range = [](float intensity) {
    return std::clamp(std::sqrt(std::max(intensity, 0.f) / 0.01f), 5.f, 100.f);
  };

  parsed.lights.reserve(static_cast<size_t>(raw_data->lights_count));
  for (cgltf_size i = 0; i < raw_data->lights_count; ++i) {
    const auto& source = raw_data->lights[i];
    GltfLight light;
    light.color = { source.color[0], source.color[1], source.color[2] };
    light.intensity = source.intensity;
    light.range = source.range;
    switch (source.type) {
      case cgltf_light_type_point:
        light.type = GltfLightType::Point;
        if (light.range <= 0.f) {
          light.range = default_range(light.intensity);
        }
        break;
      case cgltf_light_type_spot:
        light.type = GltfLightType::Spot;
        if (light.range <= 0.f) {
          light.range = default_range(light.intensity);
        }
        light.inner_cone_deg = glm::clamp(glm::degrees(source.spot_inner_cone_angle), 0.f, 89.9f);
        light.outer_cone_deg = glm::clamp(glm::degrees(source.spot_outer_cone_angle), 0.f, 89.9f);
        if (light.outer_cone_deg <= light.inner_cone_deg) {
          light.outer_cone_deg = std::min(89.9f, std::max(light.inner_cone_deg + 1.f, 45.f));
        }
        break;
      case cgltf_light_type_directional:
      default:
        light.type = GltfLightType::Directional;
        break;
    }
    parsed.lights.push_back(light);
  }

  parsed.cameras.reserve(static_cast<size_t>(raw_data->cameras_count));
  for (cgltf_size i = 0; i < raw_data->cameras_count; ++i) {
    const auto& source = raw_data->cameras[i];
    GltfCamera camera;
    if (source.type == cgltf_camera_type_orthographic) {
      camera.projection = GltfCameraProjection::Orthographic;
      camera.ortho_height = std::max(source.data.orthographic.ymag * 2.f, 0.001f);
      camera.near_plane = source.data.orthographic.znear;
      camera.far_plane = source.data.orthographic.zfar;
    } else {
      const auto& perspective = source.data.perspective;
      camera.projection = GltfCameraProjection::Perspective;
      camera.fov_y_deg = glm::degrees(perspective.yfov);
      camera.near_plane = perspective.znear;
      camera.far_plane = perspective.has_zfar ? perspective.zfar : 200.f;
    }
    parsed.cameras.push_back(camera);
  }

  parsed.mesh_primitives.resize(static_cast<size_t>(raw_data->meshes_count));
  for (cgltf_size mesh_index = 0; mesh_index < raw_data->meshes_count; ++mesh_index) {
    const auto& source_mesh = raw_data->meshes[mesh_index];
    auto& primitive_indices = parsed.mesh_primitives[static_cast<size_t>(mesh_index)];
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
      const auto* joints_attribute = find_attribute(primitive, cgltf_attribute_type_joints, 0);
      const auto* weights_attribute = find_attribute(primitive, cgltf_attribute_type_weights, 0);
      if (
        (joints_attribute && joints_attribute->data)
        != (weights_attribute && weights_attribute->data)
      ) {
        return hierro::InvalidArgument("glTF skin requires both JOINTS_0 and WEIGHTS_0");
      }
      const bool skinned = joints_attribute && joints_attribute->data && weights_attribute;
      std::vector<SkinVertex> skin_weights;
      if (skinned) {
        skin_weights.resize(vertex_count);
      }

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
        if (skinned) {
          cgltf_uint joint_values[4] { 0, 0, 0, 0 };
          float weight_values[4] { 0.f, 0.f, 0.f, 0.f };
          if (!cgltf_accessor_read_uint(joints_attribute->data, i, joint_values, 4)) {
            return hierro::InvalidArgument("failed to read glTF JOINTS_0 accessor");
          }
          if (!cgltf_accessor_read_float(weights_attribute->data, i, weight_values, 4)) {
            return hierro::InvalidArgument("failed to read glTF WEIGHTS_0 accessor");
          }
          float weight_sum = 0.f;
          for (float weight : weight_values) {
            weight_sum += std::max(weight, 0.f);
          }
          auto& skin = skin_weights[i];
          for (uint32_t joint = 0; joint < 4; ++joint) {
            skin.joints[joint] = static_cast<uint32_t>(joint_values[joint]);
            const float weight = std::max(weight_values[joint], 0.f);
            skin.weights[joint] = weight_sum > 1e-8f ? weight / weight_sum : 0.f;
          }
          if (weight_sum <= 1e-8f) {
            // A fully zero weight set would collapse every skinned vertex onto
            // the origin. Bind to the first joint instead.
            skin.weights[0] = 1.f;
          }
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
      if (skinned) {
        mesh.skin_weights = std::move(skin_weights);
      }

      ParsedMesh parsed_mesh;
      parsed_mesh.name =
        "mesh_" + std::to_string(mesh_index) + "_" + std::to_string(primitive_index);
      parsed_mesh.data = std::move(mesh);
      if (primitive.material) {
        parsed_mesh.material_index =
          static_cast<uint32_t>(primitive.material - raw_data->materials);
      }
      primitive_indices.push_back(static_cast<uint32_t>(parsed.meshes.size()));
      parsed.meshes.push_back(std::move(parsed_mesh));
    }
  }

  parsed.nodes.resize(static_cast<size_t>(raw_data->nodes_count));
  for (cgltf_size i = 0; i < raw_data->nodes_count; ++i) {
    const auto* node = &raw_data->nodes[i];
    ParsedNode parsed_node;
    if (node->has_matrix) {
      glm::vec3 scale;
      glm::quat rotation;
      glm::vec3 translation;
      glm::vec3 skew;
      glm::vec4 perspective;
      const auto matrix = glm::make_mat4(node->matrix);
      if (glm::decompose(matrix, scale, rotation, translation, skew, perspective)) {
        parsed_node.transform.scale = scale;
        parsed_node.transform.rotation = rotation;
        parsed_node.transform.position = translation;
      }
    } else {
      parsed_node.transform.position = {
        node->translation[0],
        node->translation[1],
        node->translation[2],
      };
      parsed_node.transform.rotation =
        glm::quat(node->rotation[3], node->rotation[0], node->rotation[1], node->rotation[2]);
      parsed_node.transform.scale = { node->scale[0], node->scale[1], node->scale[2] };
    }
    parsed_node.name =
      node->name && node->name[0] != '\0' ? std::string(node->name) : "node_" + std::to_string(i);
    if (node->mesh) {
      parsed_node.source_mesh = static_cast<uint32_t>(node->mesh - raw_data->meshes);
    }
    if (node->skin) {
      parsed_node.skin_index = static_cast<uint32_t>(node->skin - raw_data->skins);
    }
    if (node->light) {
      parsed_node.light_index = static_cast<uint32_t>(node->light - raw_data->lights);
    }
    if (node->camera) {
      parsed_node.camera_index = static_cast<uint32_t>(node->camera - raw_data->cameras);
    }
    parsed_node.children.reserve(static_cast<size_t>(node->children_count));
    for (cgltf_size child = 0; child < node->children_count; ++child) {
      parsed_node.children.push_back(
        static_cast<uint32_t>(node->children[child] - raw_data->nodes)
      );
    }
    parsed.nodes[static_cast<size_t>(i)] = std::move(parsed_node);
  }

  parsed.skins.resize(static_cast<size_t>(raw_data->skins_count));
  for (cgltf_size skin_index = 0; skin_index < raw_data->skins_count; ++skin_index) {
    const auto& source = raw_data->skins[skin_index];
    auto& skin = parsed.skins[static_cast<size_t>(skin_index)];
    skin.joints.reserve(static_cast<size_t>(source.joints_count));
    for (cgltf_size joint = 0; joint < source.joints_count; ++joint) {
      skin.joints.push_back(static_cast<uint32_t>(source.joints[joint] - raw_data->nodes));
    }
    skin.inverse_bind_matrices.reserve(static_cast<size_t>(source.joints_count));
    for (cgltf_size joint = 0; joint < source.joints_count; ++joint) {
      std::array<float, 16> values {};
      if (source.inverse_bind_matrices) {
        if (!cgltf_accessor_read_float(source.inverse_bind_matrices, joint, values.data(), 16)) {
          return hierro::InvalidArgument("failed to read glTF inverse bind matrices");
        }
      } else {
        values = { 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f };
      }
      skin.inverse_bind_matrices.push_back(glm::make_mat4(values.data()));
    }
  }

  parsed.animations.reserve(static_cast<size_t>(raw_data->animations_count));
  for (cgltf_size animation_index = 0; animation_index < raw_data->animations_count;
       ++animation_index) {
    const auto& source = raw_data->animations[animation_index];
    ParsedAnimation animation;
    animation.name = source.name && source.name[0] != '\0'
      ? std::string(source.name)
      : "animation_" + std::to_string(animation_index);
    animation.channels.reserve(static_cast<size_t>(source.channels_count));
    for (cgltf_size channel_index = 0; channel_index < source.channels_count; ++channel_index) {
      const auto& source_channel = source.channels[channel_index];
      if (!source_channel.target_node || !source_channel.sampler) {
        continue;
      }
      ParsedAnimationChannel channel;
      channel.target_node = static_cast<uint32_t>(source_channel.target_node - raw_data->nodes);
      switch (source_channel.target_path) {
        case cgltf_animation_path_type_translation:
          channel.target = AnimationChannel::ChannelTarget::Translation;
          break;
        case cgltf_animation_path_type_rotation:
          channel.target = AnimationChannel::ChannelTarget::Rotation;
          break;
        case cgltf_animation_path_type_scale:
          channel.target = AnimationChannel::ChannelTarget::Scale;
          break;
        default:
          continue;
      }
      const auto* sampler = source_channel.sampler;
      if (!sampler->input || !sampler->output || sampler->input->count == 0) {
        continue;
      }
      switch (sampler->interpolation) {
        case cgltf_interpolation_type_step:
          channel.interpolation = AnimationInterpolation::Step;
          break;
        case cgltf_interpolation_type_cubic_spline:
          channel.interpolation = AnimationInterpolation::CubicSpline;
          break;
        default:
          channel.interpolation = AnimationInterpolation::Linear;
          break;
      }
      channel.times.resize(static_cast<size_t>(sampler->input->count));
      for (size_t i = 0; i < channel.times.size(); ++i) {
        float value = 0.f;
        if (!cgltf_accessor_read_float(sampler->input, i, &value, 1)) {
          return hierro::InvalidArgument("failed to read glTF animation input accessor");
        }
        channel.times[i] = value;
      }
      const int components = accessor_components(sampler->output->type);
      if (components < 3) {
        continue;
      }
      channel.values.resize(static_cast<size_t>(sampler->output->count));
      for (size_t i = 0; i < channel.values.size(); ++i) {
        std::array<float, 4> value { 0.f, 0.f, 0.f, 0.f };
        if (!cgltf_accessor_read_float(
              sampler->output,
              i,
              value.data(),
              static_cast<cgltf_size>(components)
            )) {
          return hierro::InvalidArgument("failed to read glTF animation output accessor");
        }
        channel.values[i] = glm::vec4(value[0], value[1], value[2], value[3]);
      }
      animation.duration = std::max(animation.duration, channel.times.back());
      animation.interpolation = channel.interpolation;
      animation.channels.push_back(std::move(channel));
    }
    parsed.animations.push_back(std::move(animation));
  }

  if (raw_data->scene) {
    parsed.roots.reserve(static_cast<size_t>(raw_data->scene->nodes_count));
    for (cgltf_size i = 0; i < raw_data->scene->nodes_count; ++i) {
      parsed.roots.push_back(static_cast<uint32_t>(raw_data->scene->nodes[i] - raw_data->nodes));
    }
  } else {
    for (cgltf_size i = 0; i < raw_data->nodes_count; ++i) {
      if (!raw_data->nodes[i].parent) {
        parsed.roots.push_back(static_cast<uint32_t>(i));
      }
    }
  }
  return parsed;
}

namespace {
  std::atomic<uint64_t> g_gltf_prefix_serial { 0 };

  std::string normalized_source_path(const std::filesystem::path& path) {
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    const auto effective = error ? path : absolute;
    const auto canonical = std::filesystem::weakly_canonical(effective, error);
    if (!error) {
      return canonical.generic_string();
    }
    return effective.lexically_normal().generic_string();
  }
} // namespace

hierro::StatusOr<GltfAsset> build_gltf_asset(
  World& world,
  ParsedGltf parsed,
  std::string_view name_prefix,
  bool retain_resources
) {
  ASSIGN_OR_RETURN(
    RenderDevice * render,
    world.require_resource<RenderDevice>("build_gltf_asset requires RenderPlugin")
  );
  auto& renderer = render->get_renderer();
  auto& resources = render->resources();
  auto& material_assets = world.ensure_resource<Assets<StandardMaterial>>();

  std::string prefix;
  if (name_prefix.empty()) {
    prefix = parsed.default_prefix.empty() ? std::string("gltf") : parsed.default_prefix;
    prefix += "_" + std::to_string(g_gltf_prefix_serial.fetch_add(1, std::memory_order_relaxed));
  } else {
    prefix = std::string(name_prefix);
  }
  if (prefix.empty()) {
    prefix = "gltf";
  }
  const auto scoped_name = [&prefix](std::string_view base) {
    return prefix.empty() ? std::string(base) : prefix + "." + std::string(base);
  };

  GltfAsset asset;
  asset.path = parsed.source_path;
  asset.name_prefix = prefix;
  asset.lights = std::move(parsed.lights);
  asset.cameras = std::move(parsed.cameras);

  std::unordered_map<uint64_t, Handle<TextureAsset>> texture_cache;
  const auto upload_texture =
    [&](const ParsedTextureRef& ref) -> hierro::StatusOr<Handle<TextureAsset>> {
      if (ref.image_index == UINT32_MAX) {
        return Handle<TextureAsset> {};
      }
      if (ref.image_index >= parsed.images.size()) {
        return hierro::Internal("glTF texture references an invalid image");
      }
      const auto& image = parsed.images[ref.image_index];
      if (!image.valid()) {
        return hierro::IoError("glTF texture image was not decoded");
      }
      const uint64_t key = (uint64_t(ref.image_index) << 1u) | (ref.srgb ? 1u : 0u);
      if (const auto found = texture_cache.find(key); found != texture_cache.end()) {
        return found->second;
      }
      const auto format = ref.srgb ? Format::eR8G8B8A8Srgb : Format::eR8G8B8A8Unorm;
      const auto name =
        scoped_name("image_" + std::to_string(ref.image_index) + (ref.srgb ? "_srgb" : "_linear"));
      if (const auto existing = resources.find_texture(name); existing.valid()) {
        const auto texture =
          register_texture_asset(world, existing, image.width, image.height, format);
        if (!texture.valid()) {
          return hierro::Internal("glTF could not register an existing texture asset");
        }
        texture_cache.emplace(key, texture);
        asset.textures.push_back(texture);
        return texture;
      }
      ASSIGN_OR_RETURN(
        auto texture,
        Texture::create(
          renderer,
          TextureDesc { image.width, image.height, format, image.rgba.data() },
          true
        )
      );
      ASSIGN_OR_RETURN(auto handle, resources.add_texture(name, std::move(texture)));
      const auto texture_asset =
        register_texture_asset(world, handle, image.width, image.height, format);
      if (!texture_asset.valid()) {
        (void)resources.destroy(handle);
        return hierro::Internal("glTF could not register the uploaded texture asset");
      }
      texture_cache.emplace(key, texture_asset);
      asset.textures.push_back(texture_asset);
      return texture_asset;
    };

  asset.materials.reserve(parsed.materials.size());
  for (const auto& source : parsed.materials) {
    StandardMaterial material;
    material.base_color = source.base_color;
    material.metallic = source.metallic;
    material.roughness = source.roughness;
    material.emissive = source.emissive;
    material.normal_scale = source.normal_scale;
    material.alpha_cutoff = source.alpha_cutoff;
    material.alpha_mode = source.alpha_mode;
    ASSIGN_OR_RETURN(material.albedo_texture, upload_texture(source.albedo));
    ASSIGN_OR_RETURN(
      material.metallic_roughness_texture,
      upload_texture(source.metallic_roughness)
    );
    ASSIGN_OR_RETURN(material.normal_texture, upload_texture(source.normal));
    asset.materials.push_back(material_assets.add(std::move(material)));
  }

  std::vector<MeshHandle> mesh_handles(parsed.meshes.size());
  asset.meshes.reserve(parsed.meshes.size());
  for (size_t i = 0; i < parsed.meshes.size(); ++i) {
    auto& source = parsed.meshes[i];
    ASSIGN_OR_RETURN(
      mesh_handles[i],
      resources.add_mesh(scoped_name(source.name), std::move(source.data))
    );
    asset.meshes.push_back(mesh_handles[i]);
  }

  std::vector<std::vector<GltfPrimitive>> mesh_bindings(parsed.mesh_primitives.size());
  for (size_t source_mesh = 0; source_mesh < parsed.mesh_primitives.size(); ++source_mesh) {
    auto& bindings = mesh_bindings[source_mesh];
    for (const auto mesh_index : parsed.mesh_primitives[source_mesh]) {
      if (mesh_index >= mesh_handles.size()) {
        continue;
      }
      MaterialHandle material;
      const auto material_index = parsed.meshes[mesh_index].material_index;
      if (material_index < asset.materials.size()) {
        material = asset.materials[material_index];
      }
      bindings.push_back(GltfPrimitive { mesh_handles[mesh_index], material });
    }
  }

  asset.nodes.resize(parsed.nodes.size());
  for (size_t node_index = 0; node_index < parsed.nodes.size(); ++node_index) {
    const auto& source = parsed.nodes[node_index];
    auto& node = asset.nodes[node_index];
    node.name = source.name;
    node.transform = source.transform;
    node.children = source.children;
    node.skin_index = source.skin_index;
    node.light_index = source.light_index;
    node.camera_index = source.camera_index;
    if (source.source_mesh < mesh_bindings.size()) {
      node.primitives = mesh_bindings[source.source_mesh];
    }
  }
  for (size_t node_index = 0; node_index < asset.nodes.size(); ++node_index) {
    for (const auto child : asset.nodes[node_index].children) {
      if (child < asset.nodes.size()) {
        asset.nodes[child].parent = static_cast<uint32_t>(node_index);
      }
    }
  }
  asset.roots = std::move(parsed.roots);
  asset.skins.reserve(parsed.skins.size());
  for (auto& source : parsed.skins) {
    asset.skins.push_back(
      GltfSkin { std::move(source.joints), std::move(source.inverse_bind_matrices) }
    );
  }

  if (!parsed.animations.empty()) {
    auto& clip_assets = world.ensure_resource<Assets<AnimationClip>>();
    asset.animations.reserve(parsed.animations.size());
    for (auto& source : parsed.animations) {
      AnimationClip clip;
      clip.name = source.name;
      clip.duration = source.duration;
      clip.interpolation = source.interpolation;
      clip.channels.reserve(source.channels.size());
      for (const auto& source_channel : source.channels) {
        AnimationChannel channel;
        channel.target_node = source_channel.target_node;
        channel.target = source_channel.target;
        channel.interpolation = source_channel.interpolation;
        channel.times = source_channel.times;
        channel.values = source_channel.values;
        clip.channels.push_back(std::move(channel));
      }
      const auto clip_name = clip.name;
      auto handle = clip_assets.add(std::move(clip));
      asset.animations.push_back(GltfAnimation { clip_name, handle });
    }
  }

  if (retain_resources) {
    for (const auto mesh : asset.meshes) {
      resources.retain(mesh);
    }
    // Textures are owned by their TextureAsset entries, which retain the GPU
    // handle once and survive independent of any single GltfAsset instance.
  }
  return asset;
}

hierro::StatusOr<SceneInstance> instantiate_gltf(
  World& world,
  const GltfAsset& asset,
  entt::entity parent_entity,
  bool spawn_lights,
  bool spawn_cameras,
  bool activate_cameras
) {
  auto& registry = world.registry();
  const auto scoped_name = [&asset](std::string_view base) {
    return asset.name_prefix.empty() ? std::string(base)
                                     : asset.name_prefix + "." + std::string(base);
  };

  SceneInstance instance;
  instance.meshes = asset.meshes;
  instance.textures = asset.textures;
  instance.materials = asset.materials;
  instance.root = world.spawn(Transform {}, Name { asset.name_prefix + "_root" });
  instance.entities.push_back(instance.root);
  if (parent_entity != entt::null && registry.valid(parent_entity)) {
    world.set_parent(instance.root, parent_entity);
  }

  instance.nodes.assign(asset.nodes.size(), entt::null);
  std::vector<std::vector<entt::entity>> node_mesh_entities(asset.nodes.size());
  std::function<void(uint32_t, entt::entity)> import_node =
    [&](uint32_t node_index, entt::entity parent) {
      if (node_index >= asset.nodes.size() || instance.nodes[node_index] != entt::null) {
        return;
      }
      const auto& source = asset.nodes[node_index];
      const auto entity = world.spawn(source.transform);
      world.set_parent(entity, parent);
      registry.emplace<Name>(entity, Name { scoped_name(source.name) });
      instance.nodes[node_index] = entity;
      instance.entities.push_back(entity);

      if (spawn_lights && source.light_index < asset.lights.size()) {
        const auto& source_light = asset.lights[source.light_index];
        switch (source_light.type) {
          case GltfLightType::Directional: {
            auto& light = registry.emplace<DirectionalLight>(entity);
            light.direction = { 0.f, 0.f, -1.f };
            light.color = source_light.color;
            light.intensity = source_light.intensity;
            break;
          }
          case GltfLightType::Point: {
            registry.emplace<PointLight>(
              entity,
              PointLight {
                source_light.color,
                source_light.intensity,
                source_light.range,
              }
            );
            break;
          }
          case GltfLightType::Spot: {
            registry.emplace<SpotLight>(
              entity,
              SpotLight {
                source_light.color,
                source_light.intensity,
                source_light.range,
                source_light.inner_cone_deg,
                source_light.outer_cone_deg,
              }
            );
            break;
          }
        }
      }
      if (spawn_cameras && source.camera_index < asset.cameras.size()) {
        const auto& source_camera = asset.cameras[source.camera_index];
        Camera camera = source_camera.projection == GltfCameraProjection::Orthographic
          ? Camera::orthographic(
              source_camera.ortho_height,
              source_camera.near_plane,
              source_camera.far_plane
            )
          : Camera::perspective(
              source_camera.fov_y_deg,
              source_camera.near_plane,
              source_camera.far_plane
            );
        camera.active = activate_cameras;
        registry.emplace<Camera>(entity, camera);
      }

      if (source.primitives.size() == 1) {
        registry.emplace<MeshRenderer>(
          entity,
          MeshRenderer {
            source.primitives[0].mesh,
            source.primitives[0].material,
            true,
          }
        );
        node_mesh_entities[node_index].push_back(entity);
      } else if (source.primitives.size() > 1) {
        for (size_t i = 0; i < source.primitives.size(); ++i) {
          const auto child = world.spawn(
            Transform {},
            Name { scoped_name(source.name + "_primitive_" + std::to_string(i)) }
          );
          world.set_parent(child, entity);
          registry.emplace<MeshRenderer>(
            child,
            MeshRenderer {
              source.primitives[i].mesh,
              source.primitives[i].material,
              true,
            }
          );
          node_mesh_entities[node_index].push_back(child);
          instance.entities.push_back(child);
        }
      }

      for (const auto child : source.children) {
        import_node(child, entity);
      }
    };

  for (const auto root : asset.roots) {
    import_node(root, instance.root);
  }

  for (size_t node_index = 0; node_index < asset.nodes.size(); ++node_index) {
    const auto skin_index = asset.nodes[node_index].skin_index;
    if (skin_index >= asset.skins.size()) {
      continue;
    }
    const auto& source_skin = asset.skins[skin_index];
    SkinnedMesh skinned;
    skinned.inverse_bind_matrices = source_skin.inverse_bind_matrices;
    skinned.joints.reserve(source_skin.joints.size());
    for (const auto joint : source_skin.joints) {
      skinned.joints.push_back(joint < instance.nodes.size() ? instance.nodes[joint] : entt::null);
    }
    for (const auto entity : node_mesh_entities[node_index]) {
      registry.emplace_or_replace<SkinnedMesh>(entity, skinned);
    }
  }

  if (!asset.animations.empty()) {
    AnimationPlayer player;
    player.nodes = instance.nodes;
    player.clip_names.reserve(asset.animations.size());
    player.clips.reserve(asset.animations.size());
    for (const auto& animation : asset.animations) {
      player.clip_names.push_back(animation.name);
      player.clips.push_back(animation.clip);
    }
    if (!player.clips.empty()) {
      player.play(0u, true);
    }
    registry.emplace_or_replace<AnimationPlayer>(instance.root, std::move(player));
  }
  return instance;
}

Handle<GltfAsset> find_cached_gltf_asset(World& world, const std::filesystem::path& path) {
  auto* assets = world.try_resource<Assets<GltfAsset>>();
  if (!assets || path.empty()) {
    return {};
  }
  const auto normalized = normalized_source_path(path);
  Handle<GltfAsset> found {};
  assets->each([&](Handle<GltfAsset> handle, const GltfAsset& asset) {
    if (!found.valid() && !asset.path.empty() && normalized_source_path(asset.path) == normalized) {
      found = handle;
    }
  });
  return found;
}

hierro::StatusOr<Handle<GltfAsset>>
load_gltf_asset(World& world, const std::filesystem::path& path, std::string_view name_prefix) {
  if (path.empty()) {
    return hierro::InvalidArgument("load_gltf_asset: empty path");
  }
  world.ensure_resource<Assets<GltfAsset>>();
  if (const auto cached = find_cached_gltf_asset(world, path); cached.valid()) {
    return cached;
  }
  ASSIGN_OR_RETURN(auto parsed, parse_gltf_cpu(path));
  ASSIGN_OR_RETURN(auto asset, build_gltf_asset(world, std::move(parsed), name_prefix, true));
  return world.ensure_resource<Assets<GltfAsset>>().add(std::move(asset));
}

hierro::StatusOr<LoadedGltf>
commit_gltf(World& world, ParsedGltf parsed, std::string_view name_prefix) {
  ASSIGN_OR_RETURN(auto asset, build_gltf_asset(world, std::move(parsed), name_prefix, false));
  return instantiate_gltf(world, asset, entt::null);
}

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix) {
  ASSIGN_OR_RETURN(auto parsed, parse_gltf_cpu(path));
  return commit_gltf(world, std::move(parsed), name_prefix);
}

} // namespace hierro
