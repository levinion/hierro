#pragma once

#include "hierro/core/status.hpp"
#include "hierro/render/vertex.hpp"
#include "hierro/scene/components.hpp"
#include <entt/entt.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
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

struct ParsedNode {
  std::string name;
  Transform transform;
  uint32_t source_mesh = UINT32_MAX;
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
