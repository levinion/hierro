#pragma once

#include "hierro/core/ecs/plugin.hpp"
#include "hierro/core/base/status.hpp"
#include "hierro/render/app/vertex.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/scene_targets.hpp"
#include <entt/entity/fwd.hpp>
#include <memory>
#include <string_view>

namespace hierro {

class World;

MaterialHandle add_material(World& world, StandardMaterial material);
entt::entity
spawn_mesh(World& world, Transform transform, Handle<MeshAsset> mesh, MaterialHandle material);

class ScenePlugin final: public Plugin {
public:
  ScenePlugin();
  ~ScenePlugin() override;

  std::string_view name() const override;
  std::vector<PluginId> requires_plugins() const override;
  std::vector<PluginId> after_plugins() const override;
  hierro::Status build(App& app) override;

private:
  struct State;
  std::unique_ptr<State> state_;
};

} // namespace hierro
