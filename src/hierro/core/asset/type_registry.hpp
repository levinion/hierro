#pragma once

#include "hierro/core/base/status.hpp"
#include "hierro/core/ecs/world.hpp"
#include <entt/entity/entity.hpp>
#include <functional>
#include <glaze/json/generic.hpp>
#include <glaze/json/read.hpp>
#include <glaze/json/write.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace glz {

template<>
struct meta<glm::vec2> {
  using T = glm::vec2;
  static constexpr auto value = array(&T::x, &T::y);
};

template<>
struct meta<glm::vec3> {
  using T = glm::vec3;
  static constexpr auto value = array(&T::x, &T::y, &T::z);
};

template<>
struct meta<glm::vec4> {
  using T = glm::vec4;
  static constexpr auto value = array(&T::x, &T::y, &T::z, &T::w);
};

template<>
struct meta<glm::quat> {
  using T = glm::quat;
  static constexpr auto value = array(&T::w, &T::x, &T::y, &T::z);
};

} // namespace glz

namespace hierro {

using JsonValue = glz::generic;

template<typename T>
StatusOr<JsonValue> to_json(const T& value) {
  const auto encoded = glz::write_json(value);
  if (!encoded) {
    return Internal("failed to encode value as JSON");
  }
  auto parsed = glz::read_json<JsonValue>(*encoded);
  if (!parsed) {
    return Internal("failed to parse encoded JSON value");
  }
  return std::move(*parsed);
}

template<typename T>
Status patch_from_json(T& target, const JsonValue& patch) {
  const auto encoded = glz::write_json(patch);
  if (!encoded) {
    return Internal("failed to encode JSON patch");
  }
  const auto ec = glz::read<glz::opts { .error_on_unknown_keys = false }>(target, *encoded);
  if (ec) {
    std::string message = "failed to apply JSON patch";
    if (!ec.custom_error_message.empty()) {
      message += ": ";
      message += ec.custom_error_message;
    }
    return InvalidArgument(std::move(message));
  }
  return Ok();
}

inline void merge_json(JsonValue& target, const JsonValue& patch) {
  if (&target == &patch) {
    return;
  }
  const auto* patch_object = patch.get_if<JsonValue::object_t>();
  if (!patch_object) {
    target = patch;
    return;
  }
  if (!target.is_object()) {
    target = JsonValue(JsonValue::object_t {});
  }
  auto* target_object = target.get_if<JsonValue::object_t>();
  for (const auto& [key, patch_value] : *patch_object) {
    if (patch_value.is_null()) {
      target_object->erase(key);
      continue;
    }
    auto found = target_object->find(key);
    if (patch_value.is_object()) {
      if (found == target_object->end()) {
        found = target_object->emplace(key, JsonValue(JsonValue::object_t {})).first;
      }
      merge_json(found->second, patch_value);
      continue;
    }
    if (found == target_object->end()) {
      target_object->emplace(key, patch_value);
    } else {
      found->second = patch_value;
    }
  }
}

class TypeRegistry {
public:
  struct ComponentOps {
    std::function<bool(const World&, entt::entity)> has;
    std::function<StatusOr<JsonValue>(const World&, entt::entity)> get;
    std::function<Status(World&, entt::entity, const JsonValue&)> insert_or_patch;
    std::function<bool(World&, entt::entity)> remove;
  };

  struct ResourceOps {
    std::function<bool(const World&)> has;
    std::function<StatusOr<JsonValue>(const World&)> get;
    std::function<Status(World&, const JsonValue&)> set_or_patch;
  };

  template<typename T>
  void register_component(std::string name) {
    ComponentOps ops {
      .has =
        [](const World& world, entt::entity entity) {
          return world.valid(entity) && world.registry().all_of<T>(entity);
        },
      .get = [name](const World& world, entt::entity entity) -> StatusOr<JsonValue> {
        if (!world.valid(entity) || !world.registry().all_of<T>(entity)) {
          return NotFound("component '" + name + "' is not present on the entity");
        }
        return to_json(world.registry().get<T>(entity));
      },
      .insert_or_patch = [](World& world, entt::entity entity, const JsonValue& value) -> Status {
        if (!world.valid(entity)) {
          return NotFound("entity is not alive");
        }
        if (auto* existing = world.registry().try_get<T>(entity); existing) {
          T updated = *existing;
          HIERRO_RETURN_IF_ERROR(patch_from_json<T>(updated, value));
          *existing = std::move(updated);
          world.mark_changed<T>(entity);
          return Ok();
        }
        T created {};
        HIERRO_RETURN_IF_ERROR(patch_from_json<T>(created, value));
        world.emplace<T>(entity, std::move(created));
        return Ok();
      },
      .remove =
        [](World& world, entt::entity entity) {
          if (!world.valid(entity) || !world.registry().all_of<T>(entity)) {
            return false;
          }
          world.registry().remove<T>(entity);
          return true;
        },
    };
    this->register_component(std::move(name), std::move(ops));
  }

  void register_component(std::string name, ComponentOps ops) {
    this->components_.insert_or_assign(std::move(name), std::move(ops));
  }

  template<typename T>
  void register_resource(std::string name) {
    ResourceOps ops {
      .has = [](const World& world) { return world.has_resource<T>(); },
      .get = [name](const World& world) -> StatusOr<JsonValue> {
        const auto* value = world.try_resource<T>();
        if (!value) {
          return NotFound("resource '" + name + "' is not present");
        }
        return to_json(*value);
      },
      .set_or_patch = [](World& world, const JsonValue& value) -> Status {
        if (auto* existing = world.try_resource<T>(); existing) {
          T updated = *existing;
          HIERRO_RETURN_IF_ERROR(patch_from_json<T>(updated, value));
          *existing = std::move(updated);
          return Ok();
        }
        T created {};
        HIERRO_RETURN_IF_ERROR(patch_from_json<T>(created, value));
        world.insert_resource<T>(std::move(created));
        return Ok();
      },
    };
    this->register_resource(std::move(name), std::move(ops));
  }

  void register_resource(std::string name, ResourceOps ops) {
    this->resources_.insert_or_assign(std::move(name), std::move(ops));
  }

  std::vector<std::string> component_names() const {
    std::vector<std::string> names;
    names.reserve(this->components_.size());
    for (const auto& [name, _] : this->components_) {
      names.push_back(name);
    }
    return names;
  }

  std::vector<std::string> resource_names() const {
    std::vector<std::string> names;
    names.reserve(this->resources_.size());
    for (const auto& [name, _] : this->resources_) {
      names.push_back(name);
    }
    return names;
  }

  const ComponentOps* find_component(std::string_view name) const {
    const auto found = this->components_.find(name);
    return found == this->components_.end() ? nullptr : &found->second;
  }

  const ResourceOps* find_resource(std::string_view name) const {
    const auto found = this->resources_.find(name);
    return found == this->resources_.end() ? nullptr : &found->second;
  }

private:
  std::map<std::string, ComponentOps, std::less<>> components_;
  std::map<std::string, ResourceOps, std::less<>> resources_;
};

} // namespace hierro
