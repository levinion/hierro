#pragma once

#include "hierro/core/handle.hpp"
#include "hierro/core/hierarchy.hpp"
#include "hierro/core/types.hpp"
#include "hierro/render/texture_asset.hpp"
#include <algorithm>
#include <array>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>
#include <utility>

namespace hierro {

struct Name {
  std::string value;
};

struct Transform {
  glm::vec3 position { 0.f };
  glm::quat rotation { 1.f, 0.f, 0.f, 0.f };
  glm::vec3 scale { 1.f };

  glm::mat4 matrix() const {
    return glm::translate(glm::mat4(1.f), position) * glm::mat4_cast(rotation)
      * glm::scale(glm::mat4(1.f), scale);
  }

  static Transform from_xyz(float x, float y, float z) {
    return Transform { .position = { x, y, z } };
  }

  static Transform from_translation(glm::vec3 value) {
    return Transform { .position = value };
  }

  static Transform from_scale(glm::vec3 value) {
    return Transform { .scale = value };
  }

  static Transform from_scale(float uniform) {
    return Transform { .scale = { uniform, uniform, uniform } };
  }

  Transform with_translation(glm::vec3 value) const {
    auto result = *this;
    result.position = value;
    return result;
  }

  Transform with_rotation(glm::quat value) const {
    auto result = *this;
    result.rotation = value;
    return result;
  }

  Transform with_scale(glm::vec3 value) const {
    auto result = *this;
    result.scale = value;
    return result;
  }

  Transform with_scale(float uniform) const {
    return this->with_scale({ uniform, uniform, uniform });
  }

  static Transform looking_at(glm::vec3 eye, glm::vec3 target, glm::vec3 up = { 0.f, 1.f, 0.f }) {
    Transform transform;
    transform.position = eye;
    transform.rotation = glm::quat_cast(glm::inverse(glm::lookAt(eye, target, up)));
    return transform;
  }
};

struct WorldTransform {
  glm::mat4 matrix { 1.f };
};

enum class BillboardMode : uint8_t {
  CylindricalY = 0, // Face the camera around the world Y axis.
  Spherical = 1, // Face the camera from every direction.
};

struct Billboard {
  BillboardMode mode = BillboardMode::CylindricalY;
};

enum class AlphaMode : uint8_t { Opaque = 0, Mask = 1, Blend = 2 };

struct StandardMaterial {
  glm::vec4 base_color { 1.f };
  float metallic = 0.0f;
  float roughness = 0.5f;
  glm::vec3 emissive { 0.f };
  Handle<TextureAsset> albedo_texture {};
  Handle<TextureAsset> metallic_roughness_texture {};
  Handle<TextureAsset> normal_texture {};
  float normal_scale = 1.f;
  float alpha_cutoff = 0.f;
  AlphaMode alpha_mode = AlphaMode::Opaque;

  static StandardMaterial pbr(glm::vec4 base_color, float metallic = 0.f, float roughness = 0.5f) {
    StandardMaterial material;
    material.base_color = base_color;
    material.metallic = metallic;
    material.roughness = roughness;
    return material;
  }

  static StandardMaterial metal(glm::vec4 base_color, float roughness = 0.1f) {
    return StandardMaterial::pbr(base_color, 1.f, roughness);
  }

  static StandardMaterial
  glass(glm::vec4 base_color, float roughness = 0.08f, glm::vec3 emissive = glm::vec3(0.f)) {
    auto material = StandardMaterial::pbr(base_color, 0.f, roughness);
    material.emissive = emissive;
    material.alpha_mode = AlphaMode::Blend;
    return material;
  }
};

using MaterialHandle = Handle<StandardMaterial>;

struct MeshRenderer {
  MeshHandle mesh;
  MaterialHandle material {};
  bool visible = true;
};

// Per-entity material override applied at shading time. color_tint multiplies
// the sampled base color, emissive_add.rgb is added to emissive, and
// emissive_add.a blends the final albedo toward white for hit flashes.
struct MaterialTint {
  glm::vec4 color_tint { 1.f, 1.f, 1.f, 1.f };
  glm::vec4 emissive_add { 0.f, 0.f, 0.f, 0.f };
};

enum class Visibility : uint8_t {
  Inherited = 0,
  Hidden = 1,
  Visible = 2,
};

struct InheritedVisibility {
  bool visible = true;
};

struct RenderLayers {
  uint32_t mask = 1u; // Default layer 0.

  static constexpr RenderLayers layer(uint32_t index) {
    return index < 32 ? RenderLayers { 1u << index } : RenderLayers { 0u };
  }

  static constexpr RenderLayers all() {
    return RenderLayers { 0xFFFFFFFFu };
  }

  constexpr RenderLayers with(uint32_t index) const {
    return index < 32 ? RenderLayers { mask | (1u << index) } : *this;
  }

  constexpr RenderLayers without(uint32_t index) const {
    return index < 32 ? RenderLayers { mask & ~(1u << index) } : *this;
  }

  constexpr bool intersects(RenderLayers other) const {
    return (mask & other.mask) != 0u;
  }
};

enum class CameraTargetKind : uint8_t { PrimaryWindow = 0, Image = 1 };

struct CameraTarget {
  CameraTargetKind kind = CameraTargetKind::PrimaryWindow;
  std::string image_name;
  Extent2D extent { 512, 512 };
  Format format = Format::eR8G8B8A8Srgb;
};

enum class CameraProjection : uint8_t { Perspective = 0, Orthographic = 1 };

struct Camera {
  float fov_y_deg = 45.f;
  float near_plane = 0.1f;
  float far_plane = 100.f;
  bool active = true;
  int32_t order = 0;
  CameraTarget target {};
  std::array<float, 4> clear_color { 0.04f, 0.05f, 0.08f, 1.f };
  RenderLayers layers = RenderLayers::layer(0);
  CameraProjection projection = CameraProjection::Perspective;
  float ortho_height = 10.f;

  glm::mat4 projection_matrix(float aspect) const {
    const float safe_aspect = aspect > 0.f ? aspect : 1.f;
    if (projection == CameraProjection::Orthographic) {
      const float half_h = std::max(ortho_height, 0.0001f) * 0.5f;
      const float half_w = half_h * safe_aspect;
      auto proj = glm::ortho(-half_w, half_w, -half_h, half_h, near_plane, far_plane);
      proj[1][1] *= -1.f; // Vulkan clip-space Y points down.
      return proj;
    }
    auto proj = glm::perspective(glm::radians(fov_y_deg), safe_aspect, near_plane, far_plane);
    proj[1][1] *= -1.f; // Vulkan clip-space Y points down.
    return proj;
  }

  static Camera
  perspective(float fov_y_deg = 60.f, float near_plane = 0.1f, float far_plane = 200.f) {
    Camera camera;
    camera.fov_y_deg = fov_y_deg;
    camera.near_plane = near_plane;
    camera.far_plane = far_plane;
    return camera;
  }

  static Camera
  orthographic(float ortho_height = 10.f, float near_plane = -100.f, float far_plane = 100.f) {
    Camera camera;
    camera.projection = CameraProjection::Orthographic;
    camera.ortho_height = ortho_height;
    camera.near_plane = near_plane;
    camera.far_plane = far_plane;
    return camera;
  }

  static Camera
  offscreen(std::string image_name, Extent2D extent, float fov_y_deg = 55.f, int32_t order = 1) {
    Camera camera = Camera::perspective(fov_y_deg);
    camera.order = order;
    camera.target.kind = CameraTargetKind::Image;
    camera.target.image_name = std::move(image_name);
    camera.target.extent = extent;
    camera.target.format = Format::eR8G8B8A8Srgb;
    return camera;
  }
};

struct DirectionalLight {
  glm::vec3 direction { -0.4f, -1.0f, -0.5f };
  glm::vec3 color { 1.f };
  float intensity = 3.0f;
  bool cast_shadows = true;
  float shadow_max_distance = 50.f;
  float shadow_bias = 0.0005f;
};

struct PointLight {
  glm::vec3 color { 1.f };
  float intensity = 8.f;
  float range = 10.f;
};

struct SpotLight {
  glm::vec3 color { 1.f };
  float intensity = 16.f;
  float range = 18.f;
  float inner_cone_deg = 20.f;
  float outer_cone_deg = 35.f;
};

enum class DiffuseModel : uint8_t {
  Eon = 0,
  Burley = 1,
  Lambert = 2,
};

struct Environment {
  glm::vec3 sky_zenith { 0.12f, 0.32f, 0.72f };
  glm::vec3 sky_horizon { 0.60f, 0.76f, 0.92f };
  glm::vec3 ground_color { 0.14f, 0.12f, 0.11f };
  float ibl_intensity = 0.85f;
  bool draw_skybox = true;
  DiffuseModel diffuse_model = DiffuseModel::Eon;
};

} // namespace hierro
