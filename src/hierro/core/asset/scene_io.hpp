#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include "hierro/core/ecs/world.hpp"
#include <entt/entity/entity.hpp>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hierro {

struct Transient {};

StatusOr<JsonValue> serialize_scene(const World& world, std::span<const entt::entity> roots = {});
StatusOr<std::string> serialize_scene_json(
  const World& world,
  std::span<const entt::entity> roots = {},
  bool pretty = true
);
Status save_scene_file(
  const World& world,
  const std::filesystem::path& path,
  std::span<const entt::entity> roots = {},
  bool pretty = true
);
StatusOr<std::vector<entt::entity>>
instantiate_scene(World& world, const JsonValue& scene, entt::entity attach_parent = entt::null);
StatusOr<std::vector<entt::entity>> instantiate_scene_json(
  World& world,
  std::string_view json_text,
  entt::entity attach_parent = entt::null
);
StatusOr<std::vector<entt::entity>> load_scene_file(
  World& world,
  const std::filesystem::path& path,
  entt::entity attach_parent = entt::null
);
StatusOr<std::vector<entt::entity>> load_layered_scene(
  World& world,
  const std::filesystem::path& logical_path,
  entt::entity attach_parent = entt::null
);

} // namespace hierro
