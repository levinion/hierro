#pragma once

#include "hierro/core/plugin.hpp"
#include "hierro/core/status.hpp"
#include "hierro/render/vertex.hpp"
#include "hierro/scene/components.hpp"
#include <entt/entt.hpp>
#include <memory>
#include <string_view>

namespace hierro {

class World;

MaterialHandle add_material(World& world, StandardMaterial material);
hierro::StatusOr<MeshHandle> add_mesh(World& world, const MeshData& data);
entt::entity
spawn_mesh(World& world, Transform transform, MeshHandle mesh, MaterialHandle material);

void register_scene_debug_panels(World& world);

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
