#pragma once

#include <entt/entity/entity.hpp>
#include <vector>

namespace hierro {

struct Parent {
  entt::entity entity = entt::null;
};

struct Children {
  std::vector<entt::entity> entities;
};

// Maintains the bidirectional Parent/Children relation. Invalid parents are
// treated as entt::null, and cycles are rejected.
void set_parent(entt::registry& registry, entt::entity child, entt::entity parent);

// Collects the whole subtree, including legacy Parent links without a
// Children cache. Corrupt/cyclic links are tolerated.
std::vector<entt::entity> collect_subtree(entt::registry& registry, entt::entity root);

// Collects the whole subtree, detaches its root from a surviving parent, and
// destroys descendants before ancestors. Corrupt/cyclic links are tolerated.
void despawn_recursive(entt::registry& registry, entt::entity root);

} // namespace hierro
