#pragma once

#include "hierro/core/ecs/world.hpp"
#include <algorithm>
#include <concepts>
#include <entt/entity/entity.hpp>
#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

namespace hierro {

// CRTP non-owning value handle tying a World entity to a component contract.
template<typename Derived, typename Component>
  requires(!std::is_reference_v<Component> && std::movable<Component>)
class EntityHandle {
public:
  using component_type = Component;

  EntityHandle() = default;

  explicit operator bool() const noexcept {
    return this->world_ != nullptr && this->entity_ != entt::null
      && this->world_->valid(this->entity_) && this->world_->has<Component>(this->entity_);
  }

  entt::entity entity() const noexcept {
    return this->entity_;
  }

  World* world() const noexcept {
    return this->world_;
  }

  const Component* read() const {
    if (!static_cast<bool>(*this)) {
      return nullptr;
    }
    return this->world_->try_get<Component>(this->entity_);
  }

  Component* data() const {
    if (!static_cast<bool>(*this)) {
      return nullptr;
    }
    return this->world_->try_get_mut<Component>(this->entity_);
  }

  template<typename Fn>
  bool with_data(Fn&& fn) const {
    Component* component = this->data();
    if (!component) {
      return false;
    }
    std::invoke(std::forward<Fn>(fn), *component);
    return true;
  }

  template<typename Fn>
  bool with_read(Fn&& fn) const {
    const Component* component = this->read();
    if (!component) {
      return false;
    }
    std::invoke(std::forward<Fn>(fn), *component);
    return true;
  }

  template<typename Member, typename Fallback = Member>
  Member read_field(Member Component::* member, const Fallback& fallback = Fallback {}) const {
    const Component* component = this->read();
    return component ? component->*member : Member(fallback);
  }

  bool operator==(const EntityHandle& other) const noexcept {
    return this->world_ == other.world_ && this->entity_ == other.entity_;
  }

  static Derived from(World& world, entt::entity entity) noexcept {
    Derived handle;
    handle.world_ = &world;
    handle.entity_ = entity;
    return handle;
  }

  static std::vector<Derived> all(World& world) {
    std::vector<Derived> result;
    for (const auto entity : world.view<Component>()) {
      result.push_back(from(world, entity));
    }
    std::sort(result.begin(), result.end(), [](const Derived& lhs, const Derived& rhs) {
      return entt::to_integral(lhs.entity()) < entt::to_integral(rhs.entity());
    });
    return result;
  }

protected:
  World* world_ = nullptr;
  entt::entity entity_ = entt::null;
};

} // namespace hierro
