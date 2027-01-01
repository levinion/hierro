#include "hierro/scene/picking/picking_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/debug_panel.hpp"
#include "hierro/core/events.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/surface_provider.hpp"
#include "hierro/render/render_plugin.hpp"
#include "hierro/scene/gizmos_3d_plugin.hpp"
#include "hierro/scene/scene_plugin.hpp"
#include "hierro/core/transform_plugin.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_inverse.hpp>
#include <limits>
#include <string>
#include <utility>

namespace hierro {
namespace {
  constexpr float kRayEpsilon = 1e-6f;

  bool ray_box(const Ray& ray, const glm::vec3& box_min, const glm::vec3& box_max, float& enter) {
    float t_enter = 0.f;
    float t_exit = std::numeric_limits<float>::max();
    for (uint32_t axis = 0; axis < 3; ++axis) {
      if (std::abs(ray.direction[axis]) < kRayEpsilon) {
        if (ray.origin[axis] < box_min[axis] || ray.origin[axis] > box_max[axis]) {
          return false;
        }
        continue;
      }
      float t0 = (box_min[axis] - ray.origin[axis]) / ray.direction[axis];
      float t1 = (box_max[axis] - ray.origin[axis]) / ray.direction[axis];
      if (t0 > t1) {
        std::swap(t0, t1);
      }
      t_enter = std::max(t_enter, t0);
      t_exit = std::min(t_exit, t1);
      if (t_enter > t_exit) {
        return false;
      }
    }
    if (t_exit < 0.f) {
      return false;
    }
    enter = std::max(t_enter, 0.f);
    return true;
  }

  bool entity_visible(
    const entt::registry& registry,
    entt::entity entity,
    const MeshRenderer& renderer
  ) {
    if (!renderer.visible) {
      return false;
    }
    if (const auto* inherited = registry.try_get<InheritedVisibility>(entity); inherited) {
      return inherited->visible;
    }
    if (const auto* visibility = registry.try_get<Visibility>(entity); visibility) {
      return *visibility != Visibility::Hidden;
    }
    return true;
  }

  void world_bounds(
    const MeshBounds& bounds,
    const glm::mat4& model,
    glm::vec3& minimum,
    glm::vec3& maximum
  ) {
    minimum = glm::vec3(std::numeric_limits<float>::max());
    maximum = glm::vec3(-std::numeric_limits<float>::max());
    for (uint32_t corner = 0; corner < 8; ++corner) {
      const glm::vec3 local {
        (corner & 1u) != 0u ? bounds.aabb_max.x : bounds.aabb_min.x,
        (corner & 2u) != 0u ? bounds.aabb_max.y : bounds.aabb_min.y,
        (corner & 4u) != 0u ? bounds.aabb_max.z : bounds.aabb_min.z,
      };
      const glm::vec3 point = glm::vec3(model * glm::vec4(local, 1.f));
      minimum = glm::min(minimum, point);
      maximum = glm::max(maximum, point);
    }
  }
} // namespace

Ray screen_point_to_ray(
  const FrameCamera& camera,
  glm::vec2 screen_pos_logical,
  Extent2D viewport_logical
) {
  Ray ray;
  if (
    !camera.valid || viewport_logical.width == 0 || viewport_logical.height == 0
    || screen_pos_logical.x < 0.f || screen_pos_logical.y < 0.f
    || screen_pos_logical.x > float(viewport_logical.width)
    || screen_pos_logical.y > float(viewport_logical.height)
  ) {
    return ray;
  }
  const glm::vec2 ndc(
    screen_pos_logical.x / float(viewport_logical.width) * 2.f - 1.f,
    screen_pos_logical.y / float(viewport_logical.height) * 2.f - 1.f
  );
  const glm::mat4 inverse_view_proj = glm::inverse(camera.proj_unjittered * camera.view);
  const glm::vec4 near_h = inverse_view_proj * glm::vec4(ndc, 0.f, 1.f);
  const glm::vec4 far_h = inverse_view_proj * glm::vec4(ndc, 1.f, 1.f);
  if (std::abs(near_h.w) < kRayEpsilon || std::abs(far_h.w) < kRayEpsilon) {
    return ray;
  }
  ray.origin = glm::vec3(near_h) / near_h.w;
  const glm::vec3 far_point = glm::vec3(far_h) / far_h.w;
  const glm::vec3 direction = far_point - ray.origin;
  ray.direction =
    glm::length(direction) > kRayEpsilon ? glm::normalize(direction) : glm::vec3(0.f, 0.f, -1.f);
  return ray;
}

std::optional<PickingHit> raycast_scene(World& world, const Ray& ray, RenderLayers layers) {
  auto* render = world.try_resource<RenderDevice>();
  if (!render || glm::dot(ray.direction, ray.direction) < kRayEpsilon) {
    return std::nullopt;
  }
  auto& registry = world.registry();
  auto& resources = render->resources();
  std::optional<PickingHit> closest;
  float closest_distance = std::numeric_limits<float>::max();
  for (const auto entity : registry.view<const GlobalTransform, const MeshRenderer>()) {
    const auto& renderer = registry.get<MeshRenderer>(entity);
    if (!entity_visible(registry, entity, renderer)) {
      continue;
    }
    if (const auto* pickable = registry.try_get<Pickable>(entity); pickable && !pickable->enabled) {
      continue;
    }
    const auto* render_layers = registry.try_get<RenderLayers>(entity);
    const auto entity_layers = render_layers ? *render_layers : RenderLayers::layer(0);
    if (!entity_layers.intersects(layers)) {
      continue;
    }
    const auto mesh = resolve_mesh_handle(world, renderer.mesh);
    const auto bounds = resources.mesh_bounds(mesh);
    if (!bounds) {
      continue;
    }
    const auto& world_transform = registry.get<GlobalTransform>(entity);
    glm::vec3 world_min {};
    glm::vec3 world_max {};
    world_bounds(*bounds, world_transform.matrix, world_min, world_max);
    float aabb_enter = 0.f;
    if (!ray_box(ray, world_min, world_max, aabb_enter)) {
      continue;
    }

    const auto* cpu = resources.cpu_geometry(mesh);
    if (!cpu || cpu->positions.empty() || cpu->indices.size() < 3) {
      if (aabb_enter < closest_distance) {
        closest_distance = aabb_enter;
        closest = PickingHit {
          entity,
          ray.origin + ray.direction * aabb_enter,
          -ray.direction,
          aabb_enter,
        };
      }
      continue;
    }

    const glm::mat4 inverse_model = glm::inverse(world_transform.matrix);
    const glm::vec3 local_origin = glm::vec3(inverse_model * glm::vec4(ray.origin, 1.f));
    const glm::vec3 local_direction = glm::vec3(inverse_model * glm::vec4(ray.direction, 0.f));
    float entity_best = std::numeric_limits<float>::max();
    glm::vec3 entity_normal { 0.f, 1.f, 0.f };
    for (size_t i = 0; i + 2 < cpu->indices.size(); i += 3) {
      const uint32_t i0 = cpu->indices[i];
      const uint32_t i1 = cpu->indices[i + 1];
      const uint32_t i2 = cpu->indices[i + 2];
      if (
        i0 >= cpu->positions.size() || i1 >= cpu->positions.size() || i2 >= cpu->positions.size()
      ) {
        continue;
      }
      const glm::vec3& p0 = cpu->positions[i0];
      const glm::vec3 e1 = cpu->positions[i1] - p0;
      const glm::vec3 e2 = cpu->positions[i2] - p0;
      const glm::vec3 p = glm::cross(local_direction, e2);
      const float determinant = glm::dot(e1, p);
      if (std::abs(determinant) < kRayEpsilon) {
        continue;
      }
      const float inverse_determinant = 1.f / determinant;
      const glm::vec3 t = local_origin - p0;
      const float u = glm::dot(t, p) * inverse_determinant;
      if (u < 0.f || u > 1.f) {
        continue;
      }
      const glm::vec3 q = glm::cross(t, e1);
      const float v = glm::dot(local_direction, q) * inverse_determinant;
      if (v < 0.f || u + v > 1.f) {
        continue;
      }
      const float distance = glm::dot(e2, q) * inverse_determinant;
      if (distance > kRayEpsilon && distance < entity_best) {
        entity_best = distance;
        entity_normal = glm::cross(e1, e2);
      }
    }
    if (entity_best == std::numeric_limits<float>::max() || entity_best >= closest_distance) {
      continue;
    }
    glm::vec3 world_normal =
      glm::transpose(glm::inverse(glm::mat3(world_transform.matrix))) * entity_normal;
    if (glm::dot(world_normal, world_normal) < kRayEpsilon) {
      world_normal = -ray.direction;
    } else {
      world_normal = glm::normalize(world_normal);
    }
    if (glm::dot(world_normal, ray.direction) > 0.f) {
      world_normal = -world_normal;
    }
    closest_distance = entity_best;
    closest = PickingHit {
      entity,
      ray.origin + ray.direction * entity_best,
      world_normal,
      entity_best,
    };
  }
  return closest;
}

namespace {
  PointerHit pointer_hit_from_picking(const PickingHit& hit, glm::vec2 screen_position) {
    PointerHit result;
    result.screen_position = screen_position;
    result.world_position = hit.point;
    result.world_normal = hit.normal;
    result.distance = hit.distance;
    return result;
  }

  void draw_picking_debug_panel(World& w, DebugUi& ui) {
    auto* state = w.try_resource<PickingState>();
    if (!state) {
      return;
    }
    ui.checkbox("Enabled", state->enabled);
    const auto describe = [&w](const std::optional<PickingHit>& hit) {
      if (!hit) {
        return std::string("none");
      }
      std::string name = "entity " + std::to_string(entt::to_integral(hit->entity));
      if (const auto* entity_name = w.registry().try_get<Name>(hit->entity); entity_name) {
        name = entity_name->value;
      }
      return name + "  (" + std::to_string(hit->point.x) + ", " + std::to_string(hit->point.y)
        + ", " + std::to_string(hit->point.z) + ")";
    };
    ui.text("Hovered: " + describe(state->hovered));
    ui.text("Selected: " + describe(state->selected));
    if (!state->selected || !w.registry().valid(state->selected->entity)) {
      return;
    }
    const auto entity = state->selected->entity;
    auto* transform = w.registry().try_get<Transform>(entity);
    if (transform) {
      bool changed = false;
      changed =
        ui.drag_float("Position X", transform->position.x, 0.05f, -1000.f, 1000.f) || changed;
      changed =
        ui.drag_float("Position Y", transform->position.y, 0.05f, -1000.f, 1000.f) || changed;
      changed =
        ui.drag_float("Position Z", transform->position.z, 0.05f, -1000.f, 1000.f) || changed;
      changed = ui.drag_float("Scale X", transform->scale.x, 0.05f, 0.001f, 1000.f) || changed;
      changed = ui.drag_float("Scale Y", transform->scale.y, 0.05f, 0.001f, 1000.f) || changed;
      changed = ui.drag_float("Scale Z", transform->scale.z, 0.05f, 0.001f, 1000.f) || changed;
      if (changed) {
        w.mark_changed<Transform>(entity);
      }
    }
    bool visible = true;
    if (const auto* inherited = w.registry().try_get<InheritedVisibility>(entity); inherited) {
      visible = inherited->visible;
    }
    if (ui.checkbox("Visible", visible)) {
      w.registry().emplace_or_replace<Visibility>(
        entity,
        visible ? Visibility::Visible : Visibility::Hidden
      );
      w.mark_changed<Transform>(entity);
    }
  }

  void register_picking_debug_panel(World& world) {
    register_debug_panel_if_present(
      world,
      "Picking & Entity",
      200,
      false,
      [](World& w, DebugUi& ui) { draw_picking_debug_panel(w, ui); }
    );
  }

  void update_picking(World& world) {
    auto* state = world.try_resource<PickingState>();
    auto* input = world.try_resource<Input>();
    if (!state || !input) {
      return;
    }
    const glm::vec2 screen_position = input->mouse_position();
    const bool left_just_pressed = input->just_pressed(MouseButton::Left);
    const bool left_just_released = input->just_released(MouseButton::Left);
    auto* camera = world.try_resource<FrameCamera>();
    const auto* capture = world.try_resource<UiInputCapture>();
    if (!state->enabled || (capture && capture->want_mouse) || !camera || !camera->valid) {
      apply_picking_frame(
        world,
        std::nullopt,
        screen_position,
        left_just_pressed,
        left_just_released
      );
      return;
    }
    auto* render = world.try_resource<RenderDevice>();
    if (!render) {
      apply_picking_frame(
        world,
        std::nullopt,
        screen_position,
        left_just_pressed,
        left_just_released
      );
      return;
    }
    const auto display_extent = render->get_renderer().get_extent();
    const auto target_extent = render->graph().render_extent();
    if (
      display_extent.width == 0 || display_extent.height == 0 || target_extent.width == 0
      || target_extent.height == 0
    ) {
      apply_picking_frame(
        world,
        std::nullopt,
        screen_position,
        left_just_pressed,
        left_just_released
      );
      return;
    }
    float content_scale = 1.f;
    if (
      auto* surface = world.try_resource<std::shared_ptr<SurfaceProvider>>(); surface && *surface
    ) {
      content_scale = std::max((*surface)->content_scale(), 0.0001f);
    }
    const auto display_logical_extent = glm::vec2(
      std::max(1.f, float(display_extent.width) / content_scale),
      std::max(1.f, float(display_extent.height) / content_scale)
    );
    const glm::vec2 target_cursor = screen_position
      * glm::vec2(float(target_extent.width) / display_logical_extent.x,
                  float(target_extent.height) / display_logical_extent.y);
    const auto ray = screen_point_to_ray(*camera, target_cursor, target_extent);
    const auto hovered = raycast_scene(world, ray, camera->layers);
    apply_picking_frame(world, hovered, screen_position, left_just_pressed, left_just_released);
    if (state->selected) {
      auto* gizmos = world.try_resource<Gizmos3d>();
      auto& registry = world.registry();
      const auto entity = state->selected->entity;
      if (
        gizmos && render && registry.valid(entity)
        && registry.all_of<GlobalTransform, MeshRenderer>(entity)
      ) {
        const auto& renderer = registry.get<MeshRenderer>(entity);
        const auto mesh = resolve_mesh_handle(world, renderer.mesh);
        if (const auto bounds = render->resources().mesh_bounds(mesh); bounds) {
          glm::vec3 world_min {};
          glm::vec3 world_max {};
          world_bounds(*bounds, registry.get<GlobalTransform>(entity).matrix, world_min, world_max);
          gizmos->aabb(world_min, world_max, { 1.f, 0.82f, 0.12f, 1.f });
        }
      }
    }
  }
} // namespace

void apply_picking_frame(
  World& world,
  const std::optional<PickingHit>& hovered_hit,
  glm::vec2 screen_position,
  bool left_just_pressed,
  bool left_just_released
) {
  auto& state = world.ensure_resource<PickingState>();
  const auto previous_hovered = state.hovered;
  if (previous_hovered && (!hovered_hit || previous_hovered->entity != hovered_hit->entity)) {
    if (world.valid(previous_hovered->entity)) {
      world.trigger_bubbling(
        previous_hovered->entity,
        PointerLeave { pointer_hit_from_picking(*previous_hovered, screen_position) }
      );
    }
  }
  if (hovered_hit && (!previous_hovered || previous_hovered->entity != hovered_hit->entity)) {
    if (world.valid(hovered_hit->entity)) {
      world.trigger_bubbling(
        hovered_hit->entity,
        PointerEnter { pointer_hit_from_picking(*hovered_hit, screen_position) }
      );
    }
  }
  state.hovered = hovered_hit;

  if (left_just_pressed) {
    state.pressed = hovered_hit;
    state.selected = hovered_hit;
    if (hovered_hit && world.valid(hovered_hit->entity)) {
      world.send_event(EntityPickedEvent { *hovered_hit });
      world.trigger_bubbling(
        hovered_hit->entity,
        PointerDown {
          MouseButton::Left,
          pointer_hit_from_picking(*hovered_hit, screen_position),
        }
      );
    }
  }
  if (left_just_released) {
    if (state.pressed) {
      if (world.valid(state.pressed->entity)) {
        world.trigger_bubbling(
          state.pressed->entity,
          PointerUp {
            MouseButton::Left,
            pointer_hit_from_picking(*state.pressed, screen_position),
          }
        );
        if (hovered_hit && hovered_hit->entity == state.pressed->entity) {
          world.trigger_bubbling(
            hovered_hit->entity,
            PointerClick {
              MouseButton::Left,
              pointer_hit_from_picking(*hovered_hit, screen_position),
            }
          );
        }
      }
    }
    state.pressed.reset();
  }
}

std::string_view PickingPlugin::name() const {
  return "picking";
}

std::vector<PluginId> PickingPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<ScenePlugin>(), plugin_id<TransformPlugin>() };
}

hierro::Status PickingPlugin::build(App& app) {
  app.world().ensure_resource<PickingState>();
  app.add_event<EntityPickedEvent>();
  app.add_system(Stage::Startup, [](World& world) { register_picking_debug_panel(world); });
  app.add_system(Stage::Update, [](World& world) { update_picking(world); });
  return hierro::Ok();
}

} // namespace hierro
