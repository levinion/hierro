#pragma once

#include "hierro/scene/components.hpp"
#include "hierro/scene/environment_map.hpp"
#include "hierro/scene/transform_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/scene/free_camera_plugin.hpp"
#include "hierro/scene/orbit_camera_plugin.hpp"
#include "hierro/scene/gltf_loader.hpp"
#include "hierro/scene/pbr_plugin.hpp"
#include "hierro/scene/pbr/cascaded_shadow_plugin.hpp"
#include "hierro/scene/culling/culling_stats.hpp"
#include "hierro/scene/culling/frustum_culling_plugin.hpp"
#include "hierro/scene/culling/occlusion_culling_plugin.hpp"
#include "hierro/scene/culling/hiz_culling_plugin.hpp"
#include "hierro/scene/pbr/clustered_light_plugin.hpp"
#include "hierro/scene/pbr/deferred_pbr_plugin.hpp"
#include "hierro/scene/pbr/forward_pbr_plugin.hpp"
#include "hierro/scene/pbr/material_plugin.hpp"
#include "hierro/scene/pbr/secondary_camera_plugin.hpp"
#include "hierro/scene/pbr/skybox_plugin.hpp"
#include "hierro/scene/pbr/transparent_pbr_plugin.hpp"
#include "hierro/scene/post/gtao_plugin.hpp"
#include "hierro/scene/post/hiz_plugin.hpp"
#include "hierro/scene/post/ssr_plugin.hpp"
#include "hierro/scene/post/contact_shadows_plugin.hpp"
#include "hierro/scene/post/ssgi_plugin.hpp"
#include "hierro/scene/rt/ray_tracing_scene_plugin.hpp"
#include "hierro/scene/rt/ray_trace_pbr_plugin.hpp"
#include "hierro/scene/rt/ssr_rt_fallback_plugin.hpp"
#include "hierro/scene/rt/ssgi_rt_fallback_plugin.hpp"
#include "hierro/scene/post/post_process_plugin.hpp"
#include "hierro/scene/post/taa_plugin.hpp"
#include <entt/entity/fwd.hpp>
#include <string_view>

namespace hierro {

void update_world_transforms(entt::registry& registry);

} // namespace hierro
