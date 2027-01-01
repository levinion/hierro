#include "hierro/core/asset/scene_io.hpp"

#include "hierro/core/asset/asset_server.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace hierro {
namespace {

  const JsonValue::object_t* object_of(const JsonValue& value) {
    return value.get_if<JsonValue::object_t>();
  }

  const JsonValue* member(const JsonValue& value, std::string_view key) {
    const auto* object = object_of(value);
    if (!object) {
      return nullptr;
    }
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &found->second;
  }

  std::optional<uint32_t> index_value(const JsonValue& value) {
    if (!value.is_number()) {
      return std::nullopt;
    }
    const double raw = value.get<double>();
    if (
      !std::isfinite(raw) || raw < 0.0 || raw > double(std::numeric_limits<uint32_t>::max())
      || std::floor(raw) != raw
    ) {
      return std::nullopt;
    }
    return static_cast<uint32_t>(raw);
  }

  bool is_transient(const World& world, entt::entity entity) {
    return world.valid(entity) && world.registry().all_of<Transient>(entity);
  }

  bool is_under_transient(const World& world, entt::entity entity) {
    entt::entity node = entity;
    std::unordered_set<entt::entity> visited;
    while (node != entt::null && world.valid(node) && visited.insert(node).second) {
      if (world.registry().all_of<Transient>(node)) {
        return true;
      }
      const auto* parent = world.registry().try_get<Parent>(node);
      node = parent ? parent->entity : entt::null;
    }
    return false;
  }

  bool
  has_registered_component(const World& world, const TypeRegistry& types, entt::entity entity) {
    for (const auto& name : types.component_names()) {
      const auto* ops = types.find_component(name);
      if (ops && ops->has(world, entity)) {
        return true;
      }
    }
    return false;
  }

  using ChildMap = std::unordered_map<entt::entity, std::vector<entt::entity>>;

  ChildMap build_child_map(const World& world) {
    ChildMap children;
    const auto* storage = world.registry().storage<entt::entity>();
    if (!storage) {
      return children;
    }
    for (const auto entity : *storage) {
      if (!world.valid(entity)) {
        continue;
      }
      if (const auto* parent = world.registry().try_get<Parent>(entity); parent) {
        const auto parent_entity = parent->entity;
        if (parent_entity != entt::null && world.valid(parent_entity)) {
          children[parent_entity].push_back(entity);
        }
      }
      if (const auto* cached = world.registry().try_get<Children>(entity); cached) {
        for (const auto child : cached->entities) {
          if (child != entt::null && world.valid(child)) {
            children[entity].push_back(child);
          }
        }
      }
    }
    for (auto& [parent, list] : children) {
      std::sort(list.begin(), list.end(), [](entt::entity a, entt::entity b) {
        return entt::to_integral(a) < entt::to_integral(b);
      });
      list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return children;
  }

  std::vector<entt::entity> parent_first_order(
    const World& world,
    const ChildMap& children,
    const std::unordered_set<entt::entity>& included,
    const std::vector<entt::entity>& preferred_roots
  ) {
    std::vector<entt::entity> ordered;
    std::unordered_set<entt::entity> visited;
    const auto visit = [&](auto&& self, entt::entity entity) -> void {
      if (!world.valid(entity) || !included.contains(entity)) {
        return;
      }
      if (!visited.insert(entity).second) {
        return;
      }
      ordered.push_back(entity);
      if (const auto found = children.find(entity); found != children.end()) {
        for (const auto child : found->second) {
          self(self, child);
        }
      }
    };

    std::unordered_map<entt::entity, size_t> preferred_rank;
    for (size_t index = 0; index < preferred_roots.size(); ++index) {
      preferred_rank.emplace(preferred_roots[index], index);
    }
    const auto order_less = [&](entt::entity a, entt::entity b) {
      const auto a_rank = preferred_rank.find(a);
      const auto b_rank = preferred_rank.find(b);
      const size_t a_priority =
        a_rank == preferred_rank.end() ? preferred_roots.size() : a_rank->second;
      const size_t b_priority =
        b_rank == preferred_rank.end() ? preferred_roots.size() : b_rank->second;
      if (a_priority != b_priority) {
        return a_priority < b_priority;
      }
      return entt::to_integral(a) < entt::to_integral(b);
    };

    std::vector<entt::entity> roots;
    for (const auto entity : included) {
      bool has_included_parent = false;
      if (const auto* parent = world.registry().try_get<Parent>(entity); parent) {
        has_included_parent = parent->entity != entt::null && included.contains(parent->entity);
      }
      if (!has_included_parent) {
        roots.push_back(entity);
      }
    }
    std::sort(roots.begin(), roots.end(), order_less);
    for (const auto root : roots) {
      visit(visit, root);
    }

    std::vector<entt::entity> leftovers;
    for (const auto entity : included) {
      if (!visited.contains(entity)) {
        leftovers.push_back(entity);
      }
    }
    std::sort(leftovers.begin(), leftovers.end(), order_less);
    for (const auto entity : leftovers) {
      visit(visit, entity);
    }
    return ordered;
  }

  std::vector<entt::entity> collect_scene_entities(
    const World& world,
    const TypeRegistry& types,
    std::span<const entt::entity> roots
  ) {
    const auto children = build_child_map(world);
    if (!roots.empty()) {
      std::unordered_set<entt::entity> included;
      for (const auto root : roots) {
        if (root != entt::null && world.valid(root) && !is_under_transient(world, root)) {
          std::vector<entt::entity> stack { root };
          std::unordered_set<entt::entity> seen;
          while (!stack.empty()) {
            const auto entity = stack.back();
            stack.pop_back();
            if (!world.valid(entity) || !seen.insert(entity).second) {
              continue;
            }
            if (is_transient(world, entity)) {
              continue;
            }
            included.insert(entity);
            if (const auto found = children.find(entity); found != children.end()) {
              for (const auto child : found->second) {
                stack.push_back(child);
              }
            }
          }
        }
      }
      std::vector<entt::entity> preferred;
      preferred.reserve(roots.size());
      for (const auto root : roots) {
        if (included.contains(root)) {
          preferred.push_back(root);
        }
      }
      return parent_first_order(world, children, included, preferred);
    }

    std::unordered_set<entt::entity> seeds;
    const auto* storage = world.registry().storage<entt::entity>();
    if (storage) {
      for (const auto entity : *storage) {
        if (
          world.valid(entity) && !is_under_transient(world, entity)
          && has_registered_component(world, types, entity)
        ) {
          seeds.insert(entity);
        }
      }
    }

    std::unordered_set<entt::entity> included;
    for (const auto seed : seeds) {
      entt::entity node = seed;
      std::unordered_set<entt::entity> chain;
      while (node != entt::null && world.valid(node) && chain.insert(node).second) {
        included.insert(node);
        const auto* parent = world.registry().try_get<Parent>(node);
        node = parent ? parent->entity : entt::null;
      }
    }
    for (const auto seed : seeds) {
      std::vector<entt::entity> stack { seed };
      std::unordered_set<entt::entity> seen;
      while (!stack.empty()) {
        const auto entity = stack.back();
        stack.pop_back();
        if (!world.valid(entity) || !seen.insert(entity).second) {
          continue;
        }
        if (is_transient(world, entity)) {
          continue;
        }
        included.insert(entity);
        if (const auto found = children.find(entity); found != children.end()) {
          for (const auto child : found->second) {
            stack.push_back(child);
          }
        }
      }
    }
    return parent_first_order(world, children, included, {});
  }

  struct SceneEntity {
    std::optional<uint32_t> parent_index;
    const JsonValue::object_t* components = nullptr;
  };

  StatusOr<std::vector<SceneEntity>>
  parse_scene_entities(const TypeRegistry& types, const JsonValue& scene) {
    if (!object_of(scene)) {
      return InvalidArgument("scene must be a JSON object");
    }
    const auto* version = member(scene, "version");
    const auto parsed_version = version ? index_value(*version) : std::optional<uint32_t> {};
    if (!parsed_version || *parsed_version != 1u) {
      return InvalidArgument("unsupported scene version (expected 1)");
    }
    const auto* entities_value = member(scene, "entities");
    const auto* entities = entities_value ? entities_value->get_if<JsonValue::array_t>() : nullptr;
    if (!entities) {
      return InvalidArgument("scene 'entities' must be an array");
    }
    const size_t count = entities->size();
    std::vector<SceneEntity> parsed;
    parsed.reserve(count);
    for (size_t index = 0; index < count; ++index) {
      const auto& entry = (*entities)[index];
      if (!object_of(entry)) {
        return InvalidArgument("scene entity entry must be an object");
      }
      const auto* parent_value = member(entry, "parent");
      if (!parent_value) {
        return InvalidArgument("scene entity is missing 'parent'");
      }
      std::optional<uint32_t> parent_index;
      if (!parent_value->is_null()) {
        parent_index = index_value(*parent_value);
        if (!parent_index || *parent_index >= count) {
          return InvalidArgument("scene entity has an invalid 'parent' index");
        }
      }
      const auto* components_value = member(entry, "components");
      const auto* components =
        components_value ? components_value->get_if<JsonValue::object_t>() : nullptr;
      if (!components) {
        return InvalidArgument("scene entity 'components' must be an object");
      }
      for (const auto& [name, _] : *components) {
        if (!types.find_component(name)) {
          return InvalidArgument("unknown scene component: " + name);
        }
      }
      parsed.push_back(SceneEntity { parent_index, components });
    }

    std::vector<uint8_t> state(count, 0);
    const auto has_cycle = [&](auto&& self, size_t index) -> bool {
      state[index] = 1;
      if (const auto parent = parsed[index].parent_index; parent) {
        if (state[*parent] == 1) {
          return true;
        }
        if (state[*parent] == 0 && self(self, size_t(*parent))) {
          return true;
        }
      }
      state[index] = 2;
      return false;
    };
    for (size_t index = 0; index < count; ++index) {
      if (state[index] == 0 && has_cycle(has_cycle, index)) {
        return InvalidArgument("scene parent cycle detected");
      }
    }
    return parsed;
  }

  void rollback_created_entities(World& world, const std::vector<entt::entity>& created) {
    for (const auto entity : created) {
      if (world.valid(entity)) {
        world.set_parent(entity, entt::null);
      }
    }
    for (const auto entity : created) {
      if (world.valid(entity)) {
        world.despawn(entity);
      }
    }
  }

} // namespace

StatusOr<JsonValue> serialize_scene(const World& world, std::span<const entt::entity> roots) {
  const auto* types = world.try_resource<TypeRegistry>();
  if (!types) {
    return FailedPrecondition("serialize_scene requires TypeRegistry");
  }
  const auto entities = collect_scene_entities(world, *types, roots);
  std::unordered_map<entt::entity, uint32_t> indices;
  indices.reserve(entities.size());
  for (size_t index = 0; index < entities.size(); ++index) {
    indices[entities[index]] = static_cast<uint32_t>(index);
  }

  JsonValue::array_t encoded_entities;
  encoded_entities.reserve(entities.size());
  const auto component_names = types->component_names();
  for (const auto entity : entities) {
    JsonValue entry;
    const auto* parent = world.registry().try_get<Parent>(entity);
    if (parent && parent->entity != entt::null) {
      const auto found = indices.find(parent->entity);
      if (found != indices.end()) {
        entry["parent"] = JsonValue(found->second);
      } else {
        entry["parent"] = JsonValue(nullptr);
      }
    } else {
      entry["parent"] = JsonValue(nullptr);
    }
    JsonValue components(JsonValue::object_t {});
    for (const auto& name : component_names) {
      const auto* ops = types->find_component(name);
      if (!ops || !ops->has(world, entity)) {
        continue;
      }
      HIERRO_ASSIGN_OR_RETURN(auto value, ops->get(world, entity));
      components[name] = std::move(value);
    }
    entry["components"] = std::move(components);
    encoded_entities.emplace_back(std::move(entry));
  }

  JsonValue scene;
  scene["version"] = JsonValue(1);
  scene["entities"] = JsonValue(std::move(encoded_entities));
  return scene;
}

StatusOr<std::string>
serialize_scene_json(const World& world, std::span<const entt::entity> roots, bool pretty) {
  HIERRO_ASSIGN_OR_RETURN(auto scene, serialize_scene(world, roots));
  auto encoded =
    pretty ? glz::write<glz::opts { .prettify = true }>(scene) : glz::write_json(scene);
  if (!encoded) {
    return Internal("failed to encode scene JSON");
  }
  return std::move(*encoded);
}

Status save_scene_file(
  const World& world,
  const std::filesystem::path& path,
  std::span<const entt::entity> roots,
  bool pretty
) {
  if (path.empty()) {
    return InvalidArgument("save_scene_file: path must not be empty");
  }
  HIERRO_ASSIGN_OR_RETURN(auto encoded, serialize_scene_json(world, roots, pretty));
  const auto parent = path.parent_path();
  if (!parent.empty()) {
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    if (error) {
      return IoError(
        "save_scene_file: cannot create parent directory '" + parent.string()
        + "': " + error.message()
      );
    }
  }
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file) {
    return IoError("save_scene_file: failed to open '" + path.string() + "' for writing");
  }
  file << encoded;
  if (!file) {
    return IoError("save_scene_file: failed to write '" + path.string() + "'");
  }
  return Ok();
}

StatusOr<std::vector<entt::entity>>
instantiate_scene(World& world, const JsonValue& scene, entt::entity attach_parent) {
  auto* types = world.try_resource<TypeRegistry>();
  if (!types) {
    return FailedPrecondition("instantiate_scene requires TypeRegistry");
  }
  if (attach_parent != entt::null && !world.valid(attach_parent)) {
    return InvalidArgument("instantiate_scene: attach_parent is not alive");
  }
  HIERRO_ASSIGN_OR_RETURN(const auto entries, parse_scene_entities(*types, scene));

  std::vector<entt::entity> created;
  created.reserve(entries.size());
  for (size_t index = 0; index < entries.size(); ++index) {
    created.push_back(world.spawn());
  }
  for (size_t index = 0; index < entries.size(); ++index) {
    if (entries[index].parent_index) {
      world.set_parent(created[index], created[*entries[index].parent_index]);
    } else if (attach_parent != entt::null) {
      world.set_parent(created[index], attach_parent);
    }
  }
  for (size_t index = 0; index < entries.size(); ++index) {
    for (const auto& [name, value] : *entries[index].components) {
      const auto* ops = types->find_component(name);
      if (!ops) {
        rollback_created_entities(world, created);
        return InvalidArgument("unknown scene component: " + name);
      }
      const auto status = ops->insert_or_patch(world, created[index], value);
      if (!status) {
        rollback_created_entities(world, created);
        return std::unexpected(status.error());
      }
    }
  }
  return created;
}

namespace {

  Status parse_scene_json(std::string_view json_text, JsonValue& out) {
    const auto ec = glz::read<glz::opts {}>(out, json_text);
    if (ec) {
      std::string message = "failed to parse scene JSON";
      if (!ec.custom_error_message.empty()) {
        message += ": ";
        message += ec.custom_error_message;
      }
      return InvalidArgument(std::move(message));
    }
    return Ok();
  }

  StatusOr<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      return IoError("failed to open scene file '" + path.string() + "'");
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!file && !file.eof()) {
      return IoError("failed to read scene file '" + path.string() + "'");
    }
    return text;
  }

} // namespace

StatusOr<std::vector<entt::entity>>
instantiate_scene_json(World& world, std::string_view json_text, entt::entity attach_parent) {
  JsonValue scene;
  HIERRO_RETURN_IF_ERROR(parse_scene_json(json_text, scene));
  return instantiate_scene(world, scene, attach_parent);
}

StatusOr<std::vector<entt::entity>>
load_scene_file(World& world, const std::filesystem::path& path, entt::entity attach_parent) {
  HIERRO_ASSIGN_OR_RETURN(const auto text, read_text_file(path));
  return instantiate_scene_json(world, text, attach_parent);
}

StatusOr<std::vector<entt::entity>>
load_layered_scene(World& world, const std::filesystem::path& logical_path, entt::entity attach_parent) {
  if (logical_path.empty()) {
    return InvalidArgument("load_layered_scene: logical path must not be empty");
  }
  std::vector<std::filesystem::path> layers;
  if (const auto* server = world.try_resource<AssetServer>(); server) {
    layers = server->resolve_layered_paths(logical_path);
    if (layers.empty()) {
      return IoError(
        "load_layered_scene: no scene file found for '" + logical_path.string() + "'"
      );
    }
  } else {
    layers.push_back(logical_path);
  }

  JsonValue scene(JsonValue::object_t {});
  for (const auto& layer : layers) {
    HIERRO_ASSIGN_OR_RETURN(const auto text, read_text_file(layer));
    JsonValue document;
    HIERRO_RETURN_IF_ERROR(parse_scene_json(text, document));
    merge_json(scene, document);
  }
  return instantiate_scene(world, scene, attach_parent);
}

} // namespace hierro
