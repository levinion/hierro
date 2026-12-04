#pragma once

#include "hierro/scene/components.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/default_plugins.hpp"
#include "hierro/scene/fly_camera_plugin.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/scene/cascaded_shadow_plugin.hpp"
#include "hierro/scene/frustum_culling_plugin.hpp"
#include "hierro/scene/occlusion_culling_plugin.hpp"
#include "hierro/scene/deferred_pbr_plugin.hpp"
#include "hierro/scene/forward_pbr_plugin.hpp"
#include "hierro/scene/skybox_plugin.hpp"
#include "hierro/scene/ssrt_plugin.hpp"
#include "hierro/scene/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/post_process_plugin.hpp"
#include "hierro/scene/taa_plugin.hpp"
#include <entt/entt.hpp>
#include <string_view>

namespace hierro {

void update_world_transforms(entt::registry& registry);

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
