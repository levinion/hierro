#pragma once

#include <entt/entt.hpp>
#include <algorithm>
#include <cstddef>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hierro {

struct Parent {
  entt::entity entity = entt::null;
};

struct Children {
  std::vector<entt::entity> entities;
};

namespace detail {
  inline void
  remove_from_children(entt::registry& registry, entt::entity parent, entt::entity child) {
    auto* children = registry.try_get<Children>(parent);
    if (!children) {
      return;
    }
    children->entities.erase(
      std::remove(children->entities.begin(), children->entities.end(), child),
      children->entities.end()
    );
  }

  inline bool
  is_descendant_of(const entt::registry& registry, entt::entity entity, entt::entity ancestor) {
    std::unordered_set<entt::entity> visited;
    auto current = entity;
    while (current != entt::null && registry.valid(current) && visited.insert(current).second) {
      if (current == ancestor) {
        return true;
      }
      const auto* parent = registry.try_get<Parent>(current);
      current = parent ? parent->entity : entt::null;
    }
    return false;
  }
} // namespace detail

// Maintains the bidirectional Parent/Children relation. Invalid parents are
// treated as entt::null, and cycles are rejected.
inline void set_parent(entt::registry& registry, entt::entity child, entt::entity parent) {
  if (child == entt::null || !registry.valid(child)) {
    return;
  }
  if (parent == child) {
    return;
  }
  if (parent != entt::null && !registry.valid(parent)) {
    parent = entt::null;
  }

  if (parent != entt::null) {
    std::unordered_set<entt::entity> visited;
    auto ancestor = parent;
    while (ancestor != entt::null && registry.valid(ancestor) && visited.insert(ancestor).second) {
      if (ancestor == child) {
        return;
      }
      const auto* link = registry.try_get<Parent>(ancestor);
      ancestor = link ? link->entity : entt::null;
    }
  }

  if (const auto* old = registry.try_get<Parent>(child); old && registry.valid(old->entity)) {
    detail::remove_from_children(registry, old->entity, child);
  }

  if (parent == entt::null) {
    registry.remove<Parent>(child);
    return;
  }

  auto& children = registry.get_or_emplace<Children>(parent);
  if (
    std::find(children.entities.begin(), children.entities.end(), child) == children.entities.end()
  ) {
    children.entities.push_back(child);
  }
  registry.emplace_or_replace<Parent>(child, Parent { parent });
}

// Collects the whole subtree, detaches its root from a surviving parent, and
// destroys descendants before ancestors. Corrupt/cyclic links are tolerated.
inline void despawn_recursive(entt::registry& registry, entt::entity root) {
  if (root == entt::null || !registry.valid(root)) {
    return;
  }

  std::unordered_set<entt::entity> collected;
  std::vector<entt::entity> stack { root };
  while (!stack.empty()) {
    const auto entity = stack.back();
    stack.pop_back();
    if (entity == entt::null || !registry.valid(entity) || !collected.insert(entity).second) {
      continue;
    }
    if (const auto* children = registry.try_get<Children>(entity)) {
      for (const auto child : children->entities) {
        stack.push_back(child);
      }
    }
  }

  // Legacy hierarchies can have Parent links without a cached Children list.
  for (auto entity : registry.view<const Parent>()) {
    if (collected.contains(entity)) {
      continue;
    }
    if (detail::is_descendant_of(registry, entity, root)) {
      collected.insert(entity);
    }
  }

  if (
    const auto* parent = registry.try_get<Parent>(root);
    parent && parent->entity != entt::null && registry.valid(parent->entity)
  ) {
    detail::remove_from_children(registry, parent->entity, root);
  }

  while (!collected.empty()) {
    bool destroyed_leaf = false;
    for (auto it = collected.begin(); it != collected.end();) {
      const auto entity = *it;
      if (!registry.valid(entity)) {
        it = collected.erase(it);
        continue;
      }
      bool has_live_child = false;
      if (const auto* children = registry.try_get<Children>(entity)) {
        for (const auto child : children->entities) {
          if (collected.contains(child) && registry.valid(child)) {
            has_live_child = true;
            break;
          }
        }
      }
      if (has_live_child) {
        ++it;
        continue;
      }
      if (
        const auto* parent = registry.try_get<Parent>(entity);
        parent && parent->entity != entt::null && registry.valid(parent->entity)
      ) {
        detail::remove_from_children(registry, parent->entity, entity);
      }
      registry.destroy(entity);
      it = collected.erase(it);
      destroyed_leaf = true;
    }
    if (!destroyed_leaf) {
      // Malformed cycle: destroy the remaining valid entities once.
      for (const auto entity : collected) {
        if (registry.valid(entity)) {
          registry.destroy(entity);
        }
      }
      collected.clear();
    }
  }
}

} // namespace hierro
