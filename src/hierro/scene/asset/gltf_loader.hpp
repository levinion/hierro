#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/render/app/mesh_asset.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/scene/animation/animation_plugin.hpp"
#include "hierro/scene/components.hpp"
#include <entt/entity/entity.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hierro {

class World;

// One GPU-resident primitive binding shared by every instance of a blueprint.
struct GltfPrimitive {
  Handle<MeshAsset> mesh {};
  MaterialHandle material {};
};

// Immutable CPU node blueprint. Mesh/material handles and animation clips are
// shared by all instances; only entity-local components are cloned.
struct GltfNode {
  std::string name;
  Transform transform;
  uint32_t parent = UINT32_MAX;
  std::vector<uint32_t> children;
  uint32_t skin_index = UINT32_MAX;
  uint32_t light_index = UINT32_MAX;
  uint32_t camera_index = UINT32_MAX;
  std::vector<GltfPrimitive> primitives;
};

enum class GltfLightType : uint8_t { Directional = 0, Point = 1, Spot = 2 };

struct GltfLight {
  GltfLightType type = GltfLightType::Directional;
  glm::vec3 color { 1.f };
  float intensity = 1.f;
  float range = 0.f;
  float inner_cone_deg = 0.f;
  float outer_cone_deg = 45.f;
};

enum class GltfCameraProjection : uint8_t { Perspective = 0, Orthographic = 1 };

struct GltfCamera {
  GltfCameraProjection projection = GltfCameraProjection::Perspective;
  float fov_y_deg = 45.f;
  float ortho_height = 10.f;
  float near_plane = 0.1f;
  float far_plane = 200.f;
};

struct GltfSkin {
  std::vector<uint32_t> joints;
  std::vector<glm::mat4> inverse_bind_matrices;
};

struct GltfAnimation {
  std::string name;
  Handle<AnimationClip> clip {};
};

// GPU-uploaded, CPU-resident glTF blueprint. Building it never creates World
// entities; instantiate_gltf() clones an independent hierarchy on demand.
struct GltfAsset {
  std::filesystem::path path;
  std::string name_prefix;
  std::vector<GltfNode> nodes;
  std::vector<uint32_t> roots;
  std::vector<GltfSkin> skins;
  std::vector<GltfAnimation> animations;
  std::vector<GltfLight> lights;
  std::vector<GltfCamera> cameras;
  std::vector<Handle<MeshAsset>> meshes;
  std::vector<Handle<TextureAsset>> textures;
  std::vector<MaterialHandle> materials;
  float elapsed_ms = 0.f;
};

// Lightweight per-SceneRoot clone of a GltfAsset. `nodes` maps blueprint node
// indices to independent ECS entities for skinning and animation.
struct SceneInstance {
  entt::entity root = entt::null;
  std::vector<entt::entity> entities;
  std::vector<entt::entity> nodes;
  std::vector<Handle<MeshAsset>> meshes;
  std::vector<Handle<TextureAsset>> textures;
  std::vector<MaterialHandle> materials;
};

using LoadedGltf = SceneInstance;

enum class SceneRootState : uint8_t {
  Pending = 0,
  Loading = 1,
  Ready = 2,
  Failed = 3,
};

// Declarative scene entry point. Spawn this next to a Transform (and optional
// Visibility) to load a glTF synchronously during PreUpdate or asynchronously
// through AssetServer. The loaded hierarchy is attached as a child of this
// entity, so transforms and visibility inherit naturally.
struct SceneRoot {
  SceneRoot() = default;

  SceneRoot(std::filesystem::path scene_path, bool synchronous = false) :
    path(std::move(scene_path)),
    sync(synchronous) {}

  explicit SceneRoot(Handle<GltfAsset> asset_handle) : handle(asset_handle) {}

  std::filesystem::path path;
  bool sync = false;
  SceneRootState state = SceneRootState::Pending;
  Handle<GltfAsset> handle {};
  entt::entity instance_root = entt::null;
  std::string error;
  bool spawn_lights = true;
  bool spawn_cameras = true;
  bool activate_cameras = false;
};

// CPU-only decoded image. `rgba` is tightly packed 8-bit RGBA, top-left origin.
struct ParsedImage {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;

  bool valid() const {
    return this->width > 0 && this->height > 0 && !this->rgba.empty();
  }
};

struct ParsedTextureRef {
  uint32_t image_index = UINT32_MAX;
  bool srgb = true;
};

struct ParsedMaterial {
  glm::vec4 base_color { 1.f };
  float metallic = 0.f;
  float roughness = 0.5f;
  glm::vec3 emissive { 0.f };
  float normal_scale = 1.f;
  float alpha_cutoff = 0.f;
  AlphaMode alpha_mode = AlphaMode::Opaque;
  ParsedTextureRef albedo;
  ParsedTextureRef metallic_roughness;
  ParsedTextureRef normal;
};

struct ParsedMesh {
  std::string name;
  MeshData data;
  uint32_t material_index = UINT32_MAX;
};

struct ParsedSkin {
  std::vector<uint32_t> joints;
  std::vector<glm::mat4> inverse_bind_matrices;
};

struct ParsedAnimationChannel {
  uint32_t target_node = 0;
  AnimationChannel::Target target = AnimationChannel::ChannelTarget::Translation;
  AnimationClip::Interpolation interpolation = AnimationClip::Interpolation::Linear;
  std::vector<float> times;
  std::vector<glm::vec4> values;
};

struct ParsedAnimation {
  std::string name;
  float duration = 0.f;
  AnimationClip::Interpolation interpolation = AnimationClip::Interpolation::Linear;
  std::vector<ParsedAnimationChannel> channels;
};

struct ParsedNode {
  std::string name;
  Transform transform;
  uint32_t source_mesh = UINT32_MAX;
  uint32_t skin_index = UINT32_MAX;
  uint32_t light_index = UINT32_MAX;
  uint32_t camera_index = UINT32_MAX;
  std::vector<uint32_t> children;
};

// Fully CPU-resident glTF, safe to produce on a worker thread. It contains no
// Vulkan objects, World references, or ResourceManager handles.
struct ParsedGltf {
  std::filesystem::path source_path;
  std::string default_prefix;
  std::vector<ParsedImage> images;
  std::vector<ParsedMaterial> materials;
  std::vector<ParsedMesh> meshes;
  // Per source glTF mesh: indices into `meshes` (one per triangle primitive).
  std::vector<std::vector<uint32_t>> mesh_primitives;
  std::vector<ParsedNode> nodes;
  std::vector<ParsedSkin> skins;
  std::vector<ParsedAnimation> animations;
  std::vector<GltfLight> lights;
  std::vector<GltfCamera> cameras;
  std::vector<uint32_t> roots;
};

// Parses and decodes all mesh/image/material data without touching Vulkan or
// World. Safe to call from a TaskPool worker.
hierro::StatusOr<ParsedGltf> parse_gltf_cpu(const std::filesystem::path& path);

// Uploads parsed meshes/textures/materials/clips into a shared blueprint on
// the calling (main) thread. Does not create World entities.
///
/// Meshes live in Assets<MeshAsset> and textures live in Assets<TextureAsset>,
/// so both GPU resources survive independently of any single instance.
hierro::StatusOr<GltfAsset> build_gltf_asset(
  World& world,
  ParsedGltf parsed,
  std::string_view name_prefix = "",
  bool retain_resources = true
);

// Clones an independent ECS hierarchy from a shared blueprint. Pure CPU and
// safe to call for every SceneRoot that references the same asset.
hierro::StatusOr<SceneInstance> instantiate_gltf(
  World& world,
  const GltfAsset& asset,
  entt::entity parent_entity = entt::null,
  bool spawn_lights = true,
  bool spawn_cameras = true,
  bool activate_cameras = false
);

// Returns a live cached blueprint when `path` was already loaded, otherwise
// parses/uploads it once and stores it in Assets<GltfAsset>.
hierro::StatusOr<Handle<GltfAsset>>
load_gltf_asset(World& world, const std::filesystem::path& path, std::string_view name_prefix = "");

// Finds a live blueprint by source path without touching disk or the GPU.
Handle<GltfAsset> find_cached_gltf_asset(World& world, const std::filesystem::path& path);

// Backward-compatible convenience wrappers: build a blueprint and instantiate
// one hierarchy immediately.
hierro::StatusOr<LoadedGltf>
commit_gltf(World& world, ParsedGltf parsed, std::string_view name_prefix = "");

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix = "");

} // namespace hierro
