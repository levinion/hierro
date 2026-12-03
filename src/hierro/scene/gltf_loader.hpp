#pragma once

#include "hierro/core/status.hpp"
#include "hierro/scene/components.hpp"
#include <entt/entt.hpp>
#include <filesystem>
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

hierro::StatusOr<LoadedGltf>
load_gltf(World& world, const std::filesystem::path& path, std::string_view name_prefix = "");

} // namespace hierro
