#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include "hierro/scene/asset/gltf_loader.hpp"

#include "hierro/core/asset/assets.hpp"
#include "hierro/core/asset/scene_io.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/render/app/render_plugin.hpp"
#include "hierro/render/rhi/resource_manager.hpp"
#include "hierro/render/rhi/texture.hpp"
#include "hierro/render/app/texture_asset.hpp"
#include "hierro/render/app/vertex.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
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

class GltfParser {
public:
  GltfParser(const cgltf_data& data, const std::filesystem::path& path)
    : data_(data), path_(path) {}

  StatusOr<ParsedGltf> parse() {
    this->parsed_.source_path = this->path_;
    this->parsed_.default_prefix = this->path_.stem().string();
    if (this->parsed_.default_prefix.empty()) {
      this->parsed_.default_prefix = "gltf";
    }
    this->parsed_.images.resize(static_cast<size_t>(this->data_.images_count));

    HIERRO_RETURN_IF_ERROR(this->parse_materials());
    this->parse_lights();
    this->parse_cameras();
    HIERRO_RETURN_IF_ERROR(this->parse_meshes());
    this->parse_nodes();
    HIERRO_RETURN_IF_ERROR(this->parse_skins());
    HIERRO_RETURN_IF_ERROR(this->parse_animations());
    this->parse_roots();
    return std::move(this->parsed_);
  }

private:
  StatusOr<uint32_t> decode_image(const cgltf_image* image) {
    if (!image) {
      return InvalidArgument("glTF texture has no image");
    }
    const auto index = static_cast<size_t>(image - this->data_.images);
    if (index >= this->parsed_.images.size()) {
      return Internal("glTF image index is out of range");
    }
    if (this->parsed_.images[index].valid()) {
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
        return IoError("glTF " + image_name + " has no decoded buffer data");
      }
      if (view->offset > buffer->size || view->size > buffer->size - view->offset) {
        return IoError("glTF " + image_name + " buffer view is out of bounds");
      }
      if (view->size > size_t(std::numeric_limits<int>::max())) {
        return ResourceExhausted("glTF " + image_name + " is too large");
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
      const auto image_path = this->path_.parent_path() / std::filesystem::path(image->uri);
      pixels.value =
        stbi_load(image_path.string().c_str(), &width, &height, &channels, STBI_rgb_alpha);
    } else {
      return IoError("glTF " + image_name + " has neither a URI nor a buffer view");
    }

    if (!pixels.value || width <= 0 || height <= 0) {
      return IoError(
        "failed to decode glTF " + image_name + ": "
        + std::string(stbi_failure_reason() ? stbi_failure_reason() : "unknown")
      );
    }
    const auto pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    ParsedImage decoded;
    decoded.width = static_cast<uint32_t>(width);
    decoded.height = static_cast<uint32_t>(height);
    decoded.rgba.assign(pixels.value, pixels.value + pixel_count);
    this->parsed_.images[index] = std::move(decoded);
    return static_cast<uint32_t>(index);
  }

  StatusOr<ParsedTextureRef> parse_texture(const cgltf_texture_view& view, bool srgb) {
    if (!view.texture || !view.texture->image) {
      return ParsedTextureRef {};
    }
    HIERRO_ASSIGN_OR_RETURN(auto image_index, this->decode_image(view.texture->image));
    return ParsedTextureRef { image_index, srgb };
  }

  Status parse_materials() {
    this->parsed_.materials.reserve(static_cast<size_t>(this->data_.materials_count));
    for (cgltf_size i = 0; i < this->data_.materials_count; ++i) {
      const auto& source = this->data_.materials[i];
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
        HIERRO_ASSIGN_OR_RETURN(material.albedo, this->parse_texture(pbr.base_color_texture, true));
        HIERRO_ASSIGN_OR_RETURN(
          material.metallic_roughness,
          this->parse_texture(pbr.metallic_roughness_texture, false)
        );
      } else {
        material.roughness = 1.f;
      }
      material.emissive = {
        source.emissive_factor[0],
        source.emissive_factor[1],
        source.emissive_factor[2],
      };
      HIERRO_ASSIGN_OR_RETURN(material.normal, this->parse_texture(source.normal_texture, false));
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
      this->parsed_.materials.push_back(std::move(material));
    }
    return Ok();
  }

  static float default_range(float intensity) {
    return std::clamp(std::sqrt(std::max(intensity, 0.f) / 0.01f), 5.f, 100.f);
  }

  void parse_lights() {
    this->parsed_.lights.reserve(static_cast<size_t>(this->data_.lights_count));
    for (cgltf_size i = 0; i < this->data_.lights_count; ++i) {
      const auto& source = this->data_.lights[i];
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
      this->parsed_.lights.push_back(light);
    }
  }

  void parse_cameras() {
    this->parsed_.cameras.reserve(static_cast<size_t>(this->data_.cameras_count));
    for (cgltf_size i = 0; i < this->data_.cameras_count; ++i) {
      const auto& source = this->data_.cameras[i];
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
      this->parsed_.cameras.push_back(camera);
    }
  }

  Status parse_meshes() {
    this->parsed_.mesh_primitives.resize(static_cast<size_t>(this->data_.meshes_count));
    for (cgltf_size mesh_index = 0; mesh_index < this->data_.meshes_count; ++mesh_index) {
      const auto& source_mesh = this->data_.meshes[mesh_index];
      auto& primitive_indices = this->parsed_.mesh_primitives[static_cast<size_t>(mesh_index)];
      for (cgltf_size primitive_index = 0; primitive_index < source_mesh.primitives_count;
           ++primitive_index) {
        HIERRO_RETURN_IF_ERROR(
          this->parse_primitive(
            source_mesh.primitives[primitive_index],
            static_cast<size_t>(mesh_index),
            static_cast<size_t>(primitive_index),
            primitive_indices
          )
        );
      }
    }
    return Ok();
  }

  Status parse_primitive(
    const cgltf_primitive& primitive,
    size_t mesh_index,
    size_t primitive_index,
    std::vector<uint32_t>& primitive_indices
  ) {
    if (primitive.type != cgltf_primitive_type_triangles) {
      return Ok();
    }
    const auto* position_attribute = find_attribute(primitive, cgltf_attribute_type_position);
    if (!position_attribute || !position_attribute->data) {
      return Ok();
    }
    const auto* position_accessor = position_attribute->data;
    const auto vertex_count = static_cast<size_t>(position_accessor->count);
    if (vertex_count == 0) {
      return Ok();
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
      return InvalidArgument("glTF skin requires both JOINTS_0 and WEIGHTS_0");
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
        return InvalidArgument("failed to read glTF POSITION accessor");
      }
      vertex.pos = { values[0], values[1], values[2] };
      if (normal_attribute && normal_attribute->data) {
        if (!cgltf_accessor_read_float(normal_attribute->data, i, values, 3)) {
          return InvalidArgument("failed to read glTF NORMAL accessor");
        }
        vertex.normal = { values[0], values[1], values[2] };
      }
      if (tangent_attribute && tangent_attribute->data) {
        if (!cgltf_accessor_read_float(tangent_attribute->data, i, values, 4)) {
          return InvalidArgument("failed to read glTF TANGENT accessor");
        }
        vertex.tangent = { values[0], values[1], values[2], values[3] };
      }
      if (uv_attribute && uv_attribute->data) {
        if (!cgltf_accessor_read_float(uv_attribute->data, i, values, 2)) {
          return InvalidArgument("failed to read glTF TEXCOORD_0 accessor");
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
          return InvalidArgument("failed to read glTF COLOR_0 accessor");
        }
        vertex.color = { values[0], values[1], values[2] };
      }
      if (skinned) {
        cgltf_uint joint_values[4] { 0, 0, 0, 0 };
        float weight_values[4] { 0.f, 0.f, 0.f, 0.f };
        if (!cgltf_accessor_read_uint(joints_attribute->data, i, joint_values, 4)) {
          return InvalidArgument("failed to read glTF JOINTS_0 accessor");
        }
        if (!cgltf_accessor_read_float(weights_attribute->data, i, weight_values, 4)) {
          return InvalidArgument("failed to read glTF WEIGHTS_0 accessor");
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
          return InvalidArgument("glTF index accessor references a missing vertex");
        }
        mesh.indices.push_back(static_cast<uint32_t>(index));
      }
    } else {
      if (vertex_count > std::numeric_limits<uint32_t>::max()) {
        return ResourceExhausted("glTF mesh has too many vertices");
      }
      mesh.indices.resize(vertex_count);
      for (size_t i = 0; i < vertex_count; ++i) {
        mesh.indices[i] = static_cast<uint32_t>(i);
      }
    }
    if (mesh.indices.size() % 3 != 0) {
      return InvalidArgument(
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
        static_cast<uint32_t>(primitive.material - this->data_.materials);
    }
    primitive_indices.push_back(static_cast<uint32_t>(this->parsed_.meshes.size()));
    this->parsed_.meshes.push_back(std::move(parsed_mesh));
    return Ok();
  }

  void parse_nodes() {
    this->parsed_.nodes.resize(static_cast<size_t>(this->data_.nodes_count));
    for (cgltf_size i = 0; i < this->data_.nodes_count; ++i) {
      const auto* node = &this->data_.nodes[i];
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
        parsed_node.source_mesh = static_cast<uint32_t>(node->mesh - this->data_.meshes);
      }
      if (node->skin) {
        parsed_node.skin_index = static_cast<uint32_t>(node->skin - this->data_.skins);
      }
      if (node->light) {
        parsed_node.light_index = static_cast<uint32_t>(node->light - this->data_.lights);
      }
      if (node->camera) {
        parsed_node.camera_index = static_cast<uint32_t>(node->camera - this->data_.cameras);
      }
      parsed_node.children.reserve(static_cast<size_t>(node->children_count));
      for (cgltf_size child = 0; child < node->children_count; ++child) {
        parsed_node.children.push_back(
          static_cast<uint32_t>(node->children[child] - this->data_.nodes)
        );
      }
      this->parsed_.nodes[static_cast<size_t>(i)] = std::move(parsed_node);
    }
  }

  Status parse_skins() {
    this->parsed_.skins.resize(static_cast<size_t>(this->data_.skins_count));
    for (cgltf_size skin_index = 0; skin_index < this->data_.skins_count; ++skin_index) {
      const auto& source = this->data_.skins[skin_index];
      auto& skin = this->parsed_.skins[static_cast<size_t>(skin_index)];
      skin.joints.reserve(static_cast<size_t>(source.joints_count));
      for (cgltf_size joint = 0; joint < source.joints_count; ++joint) {
        skin.joints.push_back(static_cast<uint32_t>(source.joints[joint] - this->data_.nodes));
      }
      skin.inverse_bind_matrices.reserve(static_cast<size_t>(source.joints_count));
      for (cgltf_size joint = 0; joint < source.joints_count; ++joint) {
        std::array<float, 16> values {};
        if (source.inverse_bind_matrices) {
          if (!cgltf_accessor_read_float(source.inverse_bind_matrices, joint, values.data(), 16)) {
            return InvalidArgument("failed to read glTF inverse bind matrices");
          }
        } else {
          values = { 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f };
        }
        skin.inverse_bind_matrices.push_back(glm::make_mat4(values.data()));
      }
    }
    return Ok();
  }

  Status parse_animations() {
    this->parsed_.animations.reserve(static_cast<size_t>(this->data_.animations_count));
    for (cgltf_size animation_index = 0; animation_index < this->data_.animations_count;
         ++animation_index) {
      const auto& source = this->data_.animations[animation_index];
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
        channel.target_node =
          static_cast<uint32_t>(source_channel.target_node - this->data_.nodes);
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
            return InvalidArgument("failed to read glTF animation input accessor");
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
            return InvalidArgument("failed to read glTF animation output accessor");
          }
          channel.values[i] = glm::vec4(value[0], value[1], value[2], value[3]);
        }
        animation.duration = std::max(animation.duration, channel.times.back());
        animation.interpolation = channel.interpolation;
        animation.channels.push_back(std::move(channel));
      }
      this->parsed_.animations.push_back(std::move(animation));
    }
    return Ok();
  }

  void parse_roots() {
    if (this->data_.scene) {
      this->parsed_.roots.reserve(static_cast<size_t>(this->data_.scene->nodes_count));
      for (cgltf_size i = 0; i < this->data_.scene->nodes_count; ++i) {
        this->parsed_.roots.push_back(
          static_cast<uint32_t>(this->data_.scene->nodes[i] - this->data_.nodes)
        );
      }
    } else {
      for (cgltf_size i = 0; i < this->data_.nodes_count; ++i) {
        if (!this->data_.nodes[i].parent) {
          this->parsed_.roots.push_back(static_cast<uint32_t>(i));
        }
      }
    }
  }

  const cgltf_data& data_;
  const std::filesystem::path& path_;
  ParsedGltf parsed_;
};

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

std::string make_asset_prefix(std::string_view default_prefix, std::string_view name_prefix) {
  std::string prefix;
  if (name_prefix.empty()) {
    prefix = default_prefix.empty() ? std::string("gltf") : std::string(default_prefix);
    prefix += "_"
      + std::to_string(g_gltf_prefix_serial.fetch_add(1, std::memory_order_relaxed));
  } else {
    prefix = std::string(name_prefix);
  }
  if (prefix.empty()) {
    prefix = "gltf";
  }
  return prefix;
}

class GltfAssetBuilder {
public:
  GltfAssetBuilder(
    World& world,
    RenderDevice& render,
    ParsedGltf parsed,
    std::string_view name_prefix
  )
    : world_(world),
      render_(render),
      parsed_(std::move(parsed)),
      prefix_(make_asset_prefix(this->parsed_.default_prefix, name_prefix)) {
    this->asset_.path = this->parsed_.source_path;
    this->asset_.name_prefix = this->prefix_;
    this->asset_.lights = std::move(this->parsed_.lights);
    this->asset_.cameras = std::move(this->parsed_.cameras);
  }

  StatusOr<GltfAsset> build() {
    HIERRO_RETURN_IF_ERROR(this->build_materials());
    HIERRO_RETURN_IF_ERROR(this->build_meshes());
    this->build_nodes();
    this->build_skins();
    this->build_animations();
    return std::move(this->asset_);
  }

private:
  std::string scoped_name(std::string_view base) const {
    return this->prefix_.empty() ? std::string(base) : this->prefix_ + "." + std::string(base);
  }

  StatusOr<Handle<TextureAsset>> upload_texture(const ParsedTextureRef& ref) {
    if (ref.image_index == UINT32_MAX) {
      return Handle<TextureAsset> {};
    }
    if (ref.image_index >= this->parsed_.images.size()) {
      return Internal("glTF texture references an invalid image");
    }
    const auto& image = this->parsed_.images[ref.image_index];
    if (!image.valid()) {
      return IoError("glTF texture image was not decoded");
    }
    const uint64_t key = (uint64_t(ref.image_index) << 1u) | (ref.srgb ? 1u : 0u);
    if (const auto found = this->texture_cache_.find(key); found != this->texture_cache_.end()) {
      return found->second;
    }
    auto& renderer = this->render_.get_renderer();
    auto& resources = this->render_.resources();
    const auto format = ref.srgb ? Format::eR8G8B8A8Srgb : Format::eR8G8B8A8Unorm;
    const auto name = this->scoped_name(
      "image_" + std::to_string(ref.image_index) + (ref.srgb ? "_srgb" : "_linear")
    );
    if (const auto existing = resources.find_texture(name); existing.valid()) {
      const auto texture =
        register_texture_asset(this->world_, existing, image.width, image.height, format);
      if (!texture.valid()) {
        return Internal("glTF could not register an existing texture asset");
      }
      this->texture_cache_.emplace(key, texture);
      this->asset_.textures.push_back(texture);
      return texture;
    }
    HIERRO_ASSIGN_OR_RETURN(
      auto texture,
      Texture::create(
        renderer,
        TextureDesc { image.width, image.height, format, image.rgba.data() },
        true
      )
    );
    HIERRO_ASSIGN_OR_RETURN(auto handle, resources.add_texture(name, std::move(texture)));
    const auto texture_asset =
      register_texture_asset(this->world_, handle, image.width, image.height, format);
    if (!texture_asset.valid()) {
      (void)resources.destroy(handle);
      return Internal("glTF could not register the uploaded texture asset");
    }
    this->texture_cache_.emplace(key, texture_asset);
    this->asset_.textures.push_back(texture_asset);
    return texture_asset;
  }

  Status build_materials() {
    auto& material_assets = this->world_.ensure_resource<Assets<StandardMaterial>>();
    this->asset_.materials.reserve(this->parsed_.materials.size());
    for (const auto& source : this->parsed_.materials) {
      StandardMaterial material;
      material.base_color = source.base_color;
      material.metallic = source.metallic;
      material.roughness = source.roughness;
      material.emissive = source.emissive;
      material.normal_scale = source.normal_scale;
      material.alpha_cutoff = source.alpha_cutoff;
      material.alpha_mode = source.alpha_mode;
      HIERRO_ASSIGN_OR_RETURN(material.albedo_texture, this->upload_texture(source.albedo));
      HIERRO_ASSIGN_OR_RETURN(
        material.metallic_roughness_texture,
        this->upload_texture(source.metallic_roughness)
      );
      HIERRO_ASSIGN_OR_RETURN(material.normal_texture, this->upload_texture(source.normal));
      this->asset_.materials.push_back(material_assets.add(std::move(material)));
    }
    return Ok();
  }

  Status build_meshes() {
    this->asset_.meshes.reserve(this->parsed_.meshes.size());
    for (auto& source : this->parsed_.meshes) {
      HIERRO_ASSIGN_OR_RETURN(
        auto handle,
        add_mesh(this->world_, source.data, this->scoped_name(source.name))
      );
      this->asset_.meshes.push_back(handle);
    }
    return Ok();
  }

  void build_nodes() {
    std::vector<std::vector<GltfPrimitive>> mesh_bindings(this->parsed_.mesh_primitives.size());
    for (size_t source_mesh = 0; source_mesh < this->parsed_.mesh_primitives.size();
         ++source_mesh) {
      auto& bindings = mesh_bindings[source_mesh];
      for (const auto mesh_index : this->parsed_.mesh_primitives[source_mesh]) {
        if (mesh_index >= this->asset_.meshes.size()) {
          continue;
        }
        MaterialHandle material;
        const auto material_index = this->parsed_.meshes[mesh_index].material_index;
        if (material_index < this->asset_.materials.size()) {
          material = this->asset_.materials[material_index];
        }
        bindings.push_back(GltfPrimitive { this->asset_.meshes[mesh_index], material });
      }
    }

    this->asset_.nodes.resize(this->parsed_.nodes.size());
    for (size_t node_index = 0; node_index < this->parsed_.nodes.size(); ++node_index) {
      const auto& source = this->parsed_.nodes[node_index];
      auto& node = this->asset_.nodes[node_index];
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
    for (size_t node_index = 0; node_index < this->asset_.nodes.size(); ++node_index) {
      for (const auto child : this->asset_.nodes[node_index].children) {
        if (child < this->asset_.nodes.size()) {
          this->asset_.nodes[child].parent = static_cast<uint32_t>(node_index);
        }
      }
    }
    this->asset_.roots = std::move(this->parsed_.roots);
  }

  void build_skins() {
    this->asset_.skins.reserve(this->parsed_.skins.size());
    for (auto& source : this->parsed_.skins) {
      this->asset_.skins.push_back(
        GltfSkin { std::move(source.joints), std::move(source.inverse_bind_matrices) }
      );
    }
  }

  void build_animations() {
    if (this->parsed_.animations.empty()) {
      return;
    }
    auto& clip_assets = this->world_.ensure_resource<Assets<AnimationClip>>();
    this->asset_.animations.reserve(this->parsed_.animations.size());
    for (auto& source : this->parsed_.animations) {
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
      this->asset_.animations.push_back(GltfAnimation { clip_name, handle });
    }
  }

  World& world_;
  RenderDevice& render_;
  ParsedGltf parsed_;
  std::string prefix_;
  GltfAsset asset_;
  std::unordered_map<uint64_t, Handle<TextureAsset>> texture_cache_;
};

class GltfInstantiator {
public:
  GltfInstantiator(
    World& world,
    const GltfAsset& asset,
    bool spawn_lights,
    bool spawn_cameras,
    bool activate_cameras
  )
    : world_(world),
      asset_(asset),
      spawn_lights_(spawn_lights),
      spawn_cameras_(spawn_cameras),
      activate_cameras_(activate_cameras) {}

  SceneInstance instantiate(entt::entity parent_entity) {
    auto& registry = this->world_.registry();
    this->instance_.meshes = this->asset_.meshes;
    this->instance_.textures = this->asset_.textures;
    this->instance_.materials = this->asset_.materials;
    this->instance_.root = this->world_.spawn(
      Transform {},
      Name { this->asset_.name_prefix + "_root" },
      Transient {}
    );
    this->instance_.entities.push_back(this->instance_.root);
    if (parent_entity != entt::null && registry.valid(parent_entity)) {
      this->world_.set_parent(this->instance_.root, parent_entity);
    }

    this->instance_.nodes.assign(this->asset_.nodes.size(), entt::null);
    this->node_mesh_entities_.assign(this->asset_.nodes.size(), {});
    for (const auto root : this->asset_.roots) {
      this->import_node(root, this->instance_.root);
    }
    this->bind_skins();
    this->attach_animations();
    return std::move(this->instance_);
  }

private:
  std::string scoped_name(std::string_view base) const {
    return this->asset_.name_prefix.empty()
      ? std::string(base)
      : this->asset_.name_prefix + "." + std::string(base);
  }

  void attach_light(entt::entity entity, const GltfLight& source_light) {
    auto& registry = this->world_.registry();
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

  void attach_camera(entt::entity entity, const GltfCamera& source_camera) {
    auto& registry = this->world_.registry();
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
    camera.active = this->activate_cameras_;
    registry.emplace<Camera>(entity, camera);
  }

  void attach_primitives(uint32_t node_index, entt::entity entity, const GltfNode& source) {
    auto& registry = this->world_.registry();
    if (source.primitives.size() == 1) {
      registry.emplace<MeshRenderer>(
        entity,
        MeshRenderer {
          source.primitives[0].mesh,
          source.primitives[0].material,
          true,
        }
      );
      this->node_mesh_entities_[node_index].push_back(entity);
    } else if (source.primitives.size() > 1) {
      for (size_t i = 0; i < source.primitives.size(); ++i) {
        const auto child = this->world_.spawn(
          Transform {},
          Name { this->scoped_name(source.name + "_primitive_" + std::to_string(i)) }
        );
        this->world_.set_parent(child, entity);
        registry.emplace<MeshRenderer>(
          child,
          MeshRenderer {
            source.primitives[i].mesh,
            source.primitives[i].material,
            true,
          }
        );
        this->node_mesh_entities_[node_index].push_back(child);
        this->instance_.entities.push_back(child);
      }
    }
  }

  void import_node(uint32_t node_index, entt::entity parent) {
    if (node_index >= this->asset_.nodes.size()
        || this->instance_.nodes[node_index] != entt::null) {
      return;
    }
    const auto& source = this->asset_.nodes[node_index];
    auto& registry = this->world_.registry();
    const auto entity = this->world_.spawn(source.transform);
    this->world_.set_parent(entity, parent);
    registry.emplace<Name>(entity, Name { this->scoped_name(source.name) });
    this->instance_.nodes[node_index] = entity;
    this->instance_.entities.push_back(entity);

    if (this->spawn_lights_ && source.light_index < this->asset_.lights.size()) {
      this->attach_light(entity, this->asset_.lights[source.light_index]);
    }
    if (this->spawn_cameras_ && source.camera_index < this->asset_.cameras.size()) {
      this->attach_camera(entity, this->asset_.cameras[source.camera_index]);
    }
    this->attach_primitives(node_index, entity, source);

    for (const auto child : source.children) {
      this->import_node(child, entity);
    }
  }

  void bind_skins() {
    auto& registry = this->world_.registry();
    for (size_t node_index = 0; node_index < this->asset_.nodes.size(); ++node_index) {
      const auto skin_index = this->asset_.nodes[node_index].skin_index;
      if (skin_index >= this->asset_.skins.size()) {
        continue;
      }
      const auto& source_skin = this->asset_.skins[skin_index];
      SkinnedMesh skinned;
      skinned.inverse_bind_matrices = source_skin.inverse_bind_matrices;
      skinned.joints.reserve(source_skin.joints.size());
      for (const auto joint : source_skin.joints) {
        skinned.joints.push_back(
          joint < this->instance_.nodes.size() ? this->instance_.nodes[joint] : entt::null
        );
      }
      for (const auto entity : this->node_mesh_entities_[node_index]) {
        registry.emplace_or_replace<SkinnedMesh>(entity, skinned);
      }
    }
  }

  void attach_animations() {
    if (this->asset_.animations.empty()) {
      return;
    }
    auto& registry = this->world_.registry();
    AnimationPlayer player;
    player.nodes = this->instance_.nodes;
    player.clip_names.reserve(this->asset_.animations.size());
    player.clips.reserve(this->asset_.animations.size());
    for (const auto& animation : this->asset_.animations) {
      player.clip_names.push_back(animation.name);
      player.clips.push_back(animation.clip);
    }
    if (!player.clips.empty()) {
      player.play(0u, true);
    }
    registry.emplace_or_replace<AnimationPlayer>(this->instance_.root, std::move(player));
  }

  World& world_;
  const GltfAsset& asset_;
  bool spawn_lights_ = true;
  bool spawn_cameras_ = true;
  bool activate_cameras_ = false;
  SceneInstance instance_;
  std::vector<std::vector<entt::entity>> node_mesh_entities_;
};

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
  return GltfParser(*raw_data, path).parse();
}

hierro::StatusOr<GltfAsset> build_gltf_asset(
  World& world,
  ParsedGltf parsed,
  std::string_view name_prefix,
  bool retain_resources
) {
  HIERRO_ASSIGN_OR_RETURN(
    RenderDevice * render,
    world.require_resource<RenderDevice>("build_gltf_asset requires RenderPlugin")
  );
  (void)retain_resources;
  GltfAssetBuilder builder(world, *render, std::move(parsed), name_prefix);
  return builder.build();
}

hierro::StatusOr<SceneInstance> instantiate_gltf(
  World& world,
  const GltfAsset& asset,
  entt::entity parent_entity,
  bool spawn_lights,
  bool spawn_cameras,
  bool activate_cameras
) {
  GltfInstantiator instantiator(
    world,
    asset,
    spawn_lights,
    spawn_cameras,
    activate_cameras
  );
  return instantiator.instantiate(parent_entity);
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
  HIERRO_ASSIGN_OR_RETURN(auto parsed, parse_gltf_cpu(path));
  HIERRO_ASSIGN_OR_RETURN(auto asset, build_gltf_asset(world, std::move(parsed), name_prefix, true));
  return world.ensure_resource<Assets<GltfAsset>>().add(std::move(asset));
}

hierro::StatusOr<LoadedGltf>
commit_gltf(World& world, ParsedGltf parsed, std::string_view name_prefix) {
  HIERRO_ASSIGN_OR_RETURN(auto asset, build_gltf_asset(world, std::move(parsed), name_prefix, false));
  return instantiate_gltf(world, asset, entt::null);
}

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix) {
  HIERRO_ASSIGN_OR_RETURN(auto parsed, parse_gltf_cpu(path));
  return commit_gltf(world, std::move(parsed), name_prefix);
}

} // namespace hierro
