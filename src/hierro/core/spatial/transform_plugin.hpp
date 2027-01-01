#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include <entt/entity/fwd.hpp>
#include <string_view>

namespace hierro {

struct TransformPropagateSet {};

class World;

void update_world_transforms(entt::registry& registry);
void update_world_transforms_incremental(World& world);
void update_visibility(entt::registry& registry);

// Propagates Transform into GlobalTransform and computes InheritedVisibility.
class TransformPlugin final: public Plugin {
public:
  std::string_view name() const override;
  hierro::Status build(App& app) override;
};

} // namespace hierro
