#pragma once

#include "hierro/core/status.hpp"
#include "hierro/render/vertex.hpp"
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

struct LoadedGltf {
  entt::entity root = entt::null;
  std::vector<entt::entity> entities;
  std::vector<MeshHandle> meshes;
  std::vector<TextureHandle> textures;
  std::vector<MaterialHandle> materials;
};

struct GltfScene {
  std::filesystem::path path;
  uint32_t entity_count = 0;
  uint32_t mesh_count = 0;
  uint32_t texture_count = 0;
  float elapsed_ms = 0.f;
  entt::entity root = entt::null;
};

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

  std::filesystem::path path;
  bool sync = false;
  SceneRootState state = SceneRootState::Pending;
  Handle<GltfScene> handle {};
  entt::entity instance_root = entt::null;
  std::string error;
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
  std::vector<uint32_t> children;
};

// Fully CPU-resident glTF, safe to produce on a worker thread. It contains no
// Vulkan objects, World references, or ResourceManager handles.
struct ParsedGltf {
  std::string default_prefix;
  std::vector<ParsedImage> images;
  std::vector<ParsedMaterial> materials;
  std::vector<ParsedMesh> meshes;
  // Per source glTF mesh: indices into `meshes` (one per triangle primitive).
  std::vector<std::vector<uint32_t>> mesh_primitives;
  std::vector<ParsedNode> nodes;
  std::vector<ParsedSkin> skins;
  std::vector<ParsedAnimation> animations;
  std::vector<uint32_t> roots;
};

// Parses and decodes all mesh/image/material data without touching Vulkan or
// World. Safe to call from a TaskPool worker.
hierro::StatusOr<ParsedGltf> parse_gltf_cpu(const std::filesystem::path& path);

// Uploads parsed meshes/textures/materials and instantiates ECS entities on the
// calling (main) thread.
hierro::StatusOr<LoadedGltf>
commit_gltf(World& world, ParsedGltf parsed, std::string_view name_prefix = "");

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix = "");

} // namespace hierro
