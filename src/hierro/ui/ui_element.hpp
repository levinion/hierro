#pragma once

#include "hierro/core/asset/scene_io.hpp"
#include "hierro/core/ecs/world.hpp"
#include "hierro/ui/ui_components.hpp"
#include <concepts>
#include <entt/entity/entity.hpp>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace hierro::ui {

class UiChildren;

// Thin fluent wrapper over an existing ECS entity. Every method edits the
// component set directly; there is no second UI runtime or shadow state.
class UiElement {
public:
  UiElement() = default;

  UiElement(World& world, entt::entity entity) : world_(&world), mut_(&world, entity) {}

  UiElement(World& world, EntityMut entity) : world_(&world), mut_(entity) {}

  bool valid() const {
    return this->world_ != nullptr && this->mut_.valid();
  }

  explicit operator bool() const {
    return this->valid();
  }

  entt::entity entity() const {
    return this->mut_.id();
  }

  EntityMut& mut() {
    return this->mut_;
  }

  const EntityMut& mut() const {
    return this->mut_;
  }

  // Layout ---------------------------------------------------------------
  UiElement& anchor(UiAnchor value, glm::vec2 offset = { 0.f, 0.f }) {
    if (this->valid()) {
      auto& node = this->ensure<UiNode>();
      node.anchor = value;
      node.offset = offset;
    }
    return *this;
  }

  UiElement& size(float width, float height) {
    if (this->valid()) {
      this->ensure<UiNode>().size(width, height);
    }
    return *this;
  }

  UiElement& width(UiSize value) {
    if (this->valid()) {
      this->ensure<UiNode>().width = value;
    }
    return *this;
  }

  UiElement& width_px(float value) {
    if (this->valid()) {
      this->ensure<UiNode>().width_px(value);
    }
    return *this;
  }

  UiElement& height(UiSize value) {
    if (this->valid()) {
      this->ensure<UiNode>().height = value;
    }
    return *this;
  }

  UiElement& height_px(float value) {
    if (this->valid()) {
      this->ensure<UiNode>().height_px(value);
    }
    return *this;
  }

  UiElement& row(float gap = 0.f) {
    if (this->valid()) {
      this->ensure<UiNode>().row(gap);
    }
    return *this;
  }

  UiElement& column(float gap = 0.f) {
    if (this->valid()) {
      this->ensure<UiNode>().column(gap);
    }
    return *this;
  }

  UiElement& stack() {
    if (this->valid()) {
      this->ensure<UiNode>().stack();
    }
    return *this;
  }

  UiElement& center() {
    if (this->valid()) {
      this->ensure<UiNode>().center();
    }
    return *this;
  }

  UiElement& align(UiAlign value) {
    if (this->valid()) {
      this->ensure<UiNode>().align = value;
    }
    return *this;
  }

  UiElement& pad(UiEdges edges) {
    if (this->valid()) {
      this->ensure<UiNode>().pad(edges);
    }
    return *this;
  }

  UiElement& pad(float all) {
    return this->pad(UiEdges::all(all));
  }

  UiElement& pad(float horizontal, float vertical) {
    return this->pad(UiEdges::symmetric(horizontal, vertical));
  }

  UiElement& layer(int32_t z) {
    if (this->valid()) {
      this->ensure<UiNode>().layer(z);
    }
    return *this;
  }

  UiElement& clip(bool enabled = true) {
    if (this->valid()) {
      this->ensure<UiNode>().clip(enabled);
    }
    return *this;
  }

  UiElement& visible(bool value) {
    if (this->valid()) {
      this->ensure<UiNode>().visible = value;
    }
    return *this;
  }

  // Style ----------------------------------------------------------------
  UiElement& style(UiStyle value) {
    if (this->valid()) {
      this->mut_.insert(std::move(value));
    }
    return *this;
  }

  UiElement& bg(uint32_t rgba) {
    if (this->valid()) {
      this->ensure<UiStyle>().fill = rgba;
    }
    return *this;
  }

  UiElement& bg(Color color) {
    return this->bg(color.to_rgba8());
  }

  UiElement& radius(float value) {
    if (this->valid()) {
      this->ensure<UiStyle>().corner_radii = glm::vec4(value);
    }
    return *this;
  }

  UiElement& border(float width, uint32_t rgba) {
    if (this->valid()) {
      auto& style = this->ensure<UiStyle>();
      style.border_width = width;
      style.border_color = rgba;
    }
    return *this;
  }

  UiElement& border(float width, Color color) {
    return this->border(width, color.to_rgba8());
  }

  UiElement& shadow(UiShadowStyle value = {}) {
    if (this->valid()) {
      this->ensure<UiStyle>().shadow = value;
    }
    return *this;
  }

  UiElement& blur(UiBlurStyle value = {}) {
    if (this->valid()) {
      this->ensure<UiStyle>().backdrop_blur = value;
    }
    return *this;
  }

  // Text and binding -----------------------------------------------------
  UiElement& text(std::string_view value, uint32_t color = 0xffffffffu, float scale = 1.f) {
    if (this->valid()) {
      this->ensure<UiText>().set(value).with_color(color).with_scale(scale);
    }
    return *this;
  }

  UiElement& text(std::string_view value, Color color, float scale = 1.f) {
    return this->text(value, color.to_rgba8(), scale);
  }

  UiElement& text_color(uint32_t rgba) {
    if (this->valid()) {
      this->ensure<UiText>().color = rgba;
    }
    return *this;
  }

  UiElement& text_color(Color color) {
    return this->text_color(color.to_rgba8());
  }

  UiElement& text_scale(float value) {
    if (this->valid()) {
      this->ensure<UiText>().scale = value;
    }
    return *this;
  }

  UiElement& bind_text(std::function<std::string(const World&)> eval) {
    if (this->valid()) {
      (void)this->ensure<UiText>();
      this->mut_.insert(UiTextBind { std::move(eval) });
    }
    return *this;
  }

  // Interaction and pointer observers ------------------------------------
  UiElement& interactive(bool block_pointer = true) {
    if (this->valid()) {
      this->ensure<UiInteraction>().block_pointer = block_pointer;
    }
    return *this;
  }

  template<typename Fn>
  UiElement& on_click(Fn&& fn) {
    return this->on_pointer<PointerClick>(std::forward<Fn>(fn));
  }

  template<typename Fn>
  UiElement& on_down(Fn&& fn) {
    return this->on_pointer<PointerDown>(std::forward<Fn>(fn));
  }

  template<typename Fn>
  UiElement& on_up(Fn&& fn) {
    return this->on_pointer<PointerUp>(std::forward<Fn>(fn));
  }

  template<typename Fn>
  UiElement& on_enter(Fn&& fn) {
    return this->on_pointer<PointerEnter>(std::forward<Fn>(fn));
  }

  template<typename Fn>
  UiElement& on_leave(Fn&& fn) {
    return this->on_pointer<PointerLeave>(std::forward<Fn>(fn));
  }

  // Hierarchy and tags ---------------------------------------------------
  UiElement& child(entt::entity child) {
    if (this->valid() && this->world_->valid(child)) {
      this->world_->set_parent(child, this->mut_.id());
    }
    return *this;
  }

  UiElement& child(UiElement child) {
    if (this->valid() && child.valid()) {
      this->world_->set_parent(child.entity(), this->mut_.id());
    }
    return *this;
  }

  template<typename Fn>
  UiElement& with_children(Fn&& fn);

  UiElement& transient() {
    return this->insert(Transient {});
  }

  template<typename... Components>
  UiElement& insert(Components&&... components) {
    if (this->valid()) {
      const auto entity = this->mut_.id();
      (this->world_->emplace_or_replace<std::decay_t<Components>>(
         entity,
         std::forward<Components>(components)
       ),
       ...);
      (this->mark_if_nonempty<std::decay_t<Components>>(), ...);
    }
    return *this;
  }

private:
  friend class UiChildren;

  template<typename T, typename... Args>
  T& ensure(Args&&... args) {
    if (auto* existing = this->world_->try_get_mut<T>(this->mut_.id()); existing) {
      return *existing;
    }
    return this->world_->emplace<T>(this->mut_.id(), std::forward<Args>(args)...);
  }

  template<typename T>
  void mark_if_nonempty() {
    if constexpr (!std::is_empty_v<T>) {
      this->world_->mark_changed<T>(this->mut_.id());
    }
  }

  template<typename Event, typename Fn>
  UiElement& on_pointer(Fn&& fn) {
    if (!this->valid()) {
      return *this;
    }
    if (!this->world_->has<UiInteraction>(this->mut_.id())) {
      (void)this->ensure<UiInteraction>();
    }
    using FnType = std::decay_t<Fn>;
    if constexpr (std::invocable<FnType&>) {
      FnType callback(std::forward<Fn>(fn));
      this->mut_.observe<Event>([callback = std::move(callback)](World&, const Event&) mutable {
        std::invoke(callback);
      });
    } else if constexpr (
      std::invocable<FnType&, const Event&> && !std::invocable<FnType&, World&, const Event&>
      && !std::invocable<FnType&, World&, Trigger<Event>&>
    ) {
      FnType callback(std::forward<Fn>(fn));
      this->mut_.observe<Event>([callback =
                                   std::move(callback)](World&, const Event& event) mutable {
        std::invoke(callback, event);
      });
    } else {
      this->mut_.observe<Event>(std::forward<Fn>(fn));
    }
    return *this;
  }

  World* world_ = nullptr;
  EntityMut mut_ {};
};

// Lightweight child context passed to UiElement::with_children(). Direct
// constructors and add() attach the spawned entity to the parent entity.
class UiChildren {
public:
  UiChildren() = default;

  UiChildren(World& world, entt::entity parent) : world_(&world), parent_(parent) {}

  entt::entity parent() const {
    return this->parent_;
  }

  UiElement add(entt::entity child) const {
    if (
      this->world_ && this->parent_ != entt::null && this->world_->valid(this->parent_)
      && this->world_->valid(child)
    ) {
      this->world_->set_parent(child, this->parent_);
    }
    return this->world_ ? UiElement(*this->world_, child) : UiElement {};
  }

  UiElement add(UiElement child) const {
    if (child.valid()) {
      this->add(child.entity());
    }
    return child;
  }

  UiElement box() const;
  UiElement row(float gap = 0.f) const;
  UiElement column(float gap = 0.f) const;
  UiElement pill() const;
  UiElement card() const;
  UiElement text(std::string_view value, uint32_t color = 0xffffffffu, float scale = 1.f) const;
  UiElement text(std::string_view value, Color color, float scale = 1.f) const;
  UiElement button(std::string_view label) const;

private:
  World* world_ = nullptr;
  entt::entity parent_ = entt::null;
};

inline UiElement box(World& world) {
  return UiElement(world, world.spawn(UiNode {}));
}

inline UiElement row(World& world, float gap = 0.f) {
  UiNode node;
  node.row(gap);
  return UiElement(world, world.spawn(node));
}

inline UiElement column(World& world, float gap = 0.f) {
  UiNode node;
  node.column(gap);
  return UiElement(world, world.spawn(node));
}

inline UiElement pill(World& world) {
  UiNode node;
  node.row(0.f).center().pad(UiEdges::symmetric(14.f, 10.f));
  return UiElement(world, world.spawn(node, UiStyle::glass_pill()));
}

inline UiElement card(World& world) {
  UiNode node;
  node.column(0.f).pad(UiEdges::all(16.f));
  return UiElement(world, world.spawn(node, UiStyle::card()));
}

inline UiElement
text(World& world, std::string_view value, uint32_t color = 0xffffffffu, float scale = 1.f) {
  UiText label;
  label.set(value).with_color(color).with_scale(scale);
  return UiElement(world, world.spawn(UiNode {}, std::move(label)));
}

inline UiElement text(World& world, std::string_view value, Color color, float scale = 1.f) {
  return ui::text(world, value, color.to_rgba8(), scale);
}

inline UiElement button(World& world, std::string_view label) {
  UiNode node;
  node.row(0.f).center().pad(UiEdges::symmetric(14.f, 8.f));
  UiText text_component;
  text_component.set(label);
  return UiElement(
    world,
    world.spawn(node, UiStyle::solid(0x2a3b50eeu, 6.f), std::move(text_component), UiInteraction {})
  );
}

inline UiElement UiChildren::box() const {
  return this->world_ ? this->add(ui::box(*this->world_)) : UiElement {};
}

inline UiElement UiChildren::row(float gap) const {
  return this->world_ ? this->add(ui::row(*this->world_, gap)) : UiElement {};
}

inline UiElement UiChildren::column(float gap) const {
  return this->world_ ? this->add(ui::column(*this->world_, gap)) : UiElement {};
}

inline UiElement UiChildren::pill() const {
  return this->world_ ? this->add(ui::pill(*this->world_)) : UiElement {};
}

inline UiElement UiChildren::card() const {
  return this->world_ ? this->add(ui::card(*this->world_)) : UiElement {};
}

inline UiElement UiChildren::text(std::string_view value, uint32_t color, float scale) const {
  return this->world_ ? this->add(ui::text(*this->world_, value, color, scale)) : UiElement {};
}

inline UiElement UiChildren::text(std::string_view value, Color color, float scale) const {
  return this->world_ ? this->add(ui::text(*this->world_, value, color, scale)) : UiElement {};
}

inline UiElement UiChildren::button(std::string_view label) const {
  return this->world_ ? this->add(ui::button(*this->world_, label)) : UiElement {};
}

template<typename Fn>
UiElement& UiElement::with_children(Fn&& fn) {
  if (this->valid()) {
    UiChildren children(*this->world_, this->mut_.id());
    std::invoke(std::forward<Fn>(fn), children);
  }
  return *this;
}

} // namespace hierro::ui
