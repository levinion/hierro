#pragma once

#include "hierro/scene/components.hpp"
#include <entt/entt.hpp>
#include <string_view>

namespace hierro {

class Scene {
public:
  Scene() = default;

  entt::entity create_entity(std::string_view name = "");
  void destroy_entity(entt::entity entity);

  entt::registry& registry();
  const entt::registry& registry() const;

  // Recomputes every WorldTransform in parent order. Cyclic or invalid parent
  // links degenerate to a root transform instead of recursing forever.
  void update_transforms();

private:
  entt::registry registry_;
};

} // namespace hierro
