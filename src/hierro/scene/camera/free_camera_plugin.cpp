#include "hierro/scene/camera/free_camera_plugin.hpp"
#include "hierro/core/ecs/app.hpp"
#include "hierro/core/input/input.hpp"
#include "hierro/core/spatial/time.hpp"
#include "hierro/core/asset/type_registry.hpp"
#include "hierro/scene/components.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace hierro {

struct FreeCameraConfigData {
  bool enabled = true;
  float move_speed = 4.f;
  float boost_multiplier = 2.5f;
  float look_sensitivity = 0.0025f;
  float min_speed = 0.5f;
  float max_speed = 64.f;
  float scroll_speed_factor = 1.15f;
  float damping = 12.f;
  bool toggle_cursor_lock_with_m = true;
  glm::vec3 world_up { 0.f, 1.f, 0.f };
  float yaw = 0.f;
  float pitch = 0.f;
};

namespace {
  FreeCameraConfigData extract_free_camera_config(const FreeCamera& free) {
    return FreeCameraConfigData {
      .enabled = free.enabled,
      .move_speed = free.move_speed,
      .boost_multiplier = free.boost_multiplier,
      .look_sensitivity = free.look_sensitivity,
      .min_speed = free.min_speed,
      .max_speed = free.max_speed,
      .scroll_speed_factor = free.scroll_speed_factor,
      .damping = free.damping,
      .toggle_cursor_lock_with_m = free.toggle_cursor_lock_with_m,
      .world_up = free.world_up,
      .yaw = free.yaw,
      .pitch = free.pitch,
    };
  }

  void apply_free_camera_config(FreeCamera& free, const FreeCameraConfigData& data) {
    free.enabled = data.enabled;
    free.move_speed = data.move_speed;
    free.boost_multiplier = data.boost_multiplier;
    free.look_sensitivity = data.look_sensitivity;
    free.min_speed = data.min_speed;
    free.max_speed = data.max_speed;
    free.scroll_speed_factor = data.scroll_speed_factor;
    free.damping = data.damping;
    free.toggle_cursor_lock_with_m = data.toggle_cursor_lock_with_m;
    free.world_up = data.world_up;
    free.yaw = data.yaw;
    free.pitch = data.pitch;
  }

  glm::vec3 safe_up(const glm::vec3& up) {
    return glm::dot(up, up) > 0.000001f ? glm::normalize(up) : glm::vec3(0.f, 1.f, 0.f);
  }

  glm::vec3 yaw_reference(const glm::vec3& up) {
    const glm::vec3 reference(0.f, 0.f, -1.f);
    return std::abs(glm::dot(reference, up)) > 0.95f ? glm::vec3(0.f, -1.f, 0.f) : reference;
  }

  glm::quat rotation_from_forward(const glm::vec3& forward, const glm::vec3& up) {
    const glm::vec3 right = glm::normalize(glm::cross(forward, up));
    const glm::vec3 corrected_up = glm::normalize(glm::cross(right, forward));
    return glm::quat_cast(glm::mat3(right, corrected_up, -forward));
  }

  hierro::Status update_free_camera(World& world, bool& cursor_locked_state) {
    auto* time = world.try_resource<Time>();
    auto* input = world.try_resource<Input>();
    if (!time || !input) {
      return hierro::FailedPrecondition("FreeCamera requires Time and Input resources");
    }
    auto* capture = world.try_resource<UiInputCapture>();
    auto* cursor_options = world.try_resource<CursorOptions>();
    const bool want_mouse = capture && capture->want_mouse;
    const bool want_keyboard = capture && capture->want_keyboard;
    const float delta_seconds = std::max(time->unscaled_delta_seconds, 0.f);
    const glm::vec2 scroll = input->scroll_delta();
    const bool right_look = input->pressed(MouseButton::Right) && !want_mouse;
    const bool toggle_lock = input->just_pressed(Key::M) && !want_mouse;
    bool toggle_consumed = false;
    bool lock_requested = false;

    auto view = world.registry().view<Transform, const Camera, FreeCamera>();
    view.each([&](
                entt::entity entity,
                Transform& transform,
                const Camera& camera,
                FreeCamera& free
              ) {
      if (!camera.active || !free.enabled) {
        return;
      }

      if (toggle_lock && free.toggle_cursor_lock_with_m && !toggle_consumed) {
        free.cursor_lock_toggled = !free.cursor_lock_toggled;
        toggle_consumed = true;
      }

      const bool look = right_look || (free.cursor_lock_toggled && !want_mouse);
      free.cursor_locked = look;
      lock_requested = lock_requested || look;

      bool speed_changed = false;
      if (!want_mouse && std::abs(scroll.y) > 0.0001f) {
        const float min_speed = std::min(free.min_speed, free.max_speed);
        const float max_speed = std::max(free.min_speed, free.max_speed);
        const float factor = std::max(free.scroll_speed_factor, 0.01f);
        free.move_speed =
          std::clamp(free.move_speed * std::pow(factor, scroll.y), min_speed, max_speed);
        speed_changed = true;
      }

      const glm::vec3 up = safe_up(free.world_up);
      const glm::vec3 reference = yaw_reference(up);
      const glm::vec3 forward0 = glm::normalize(reference - up * glm::dot(reference, up));
      const glm::vec3 right0 = glm::normalize(glm::cross(forward0, up));

      if (!free.initialized) {
        const glm::vec3 initial_forward =
          glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
        free.yaw =
          std::atan2(glm::dot(initial_forward, right0), glm::dot(initial_forward, forward0));
        free.pitch = std::asin(std::clamp(glm::dot(initial_forward, up), -1.f, 1.f));
        free.initialized = true;
      }

      if (look) {
        const glm::vec2 delta = input->mouse_delta();
        free.yaw += delta.x * free.look_sensitivity;
        free.pitch = std::clamp(free.pitch - delta.y * free.look_sensitivity, -1.55f, 1.55f);
      }

      const glm::vec3 forward =
        std::cos(free.pitch) * (std::cos(free.yaw) * forward0 + std::sin(free.yaw) * right0)
        + std::sin(free.pitch) * up;
      const glm::vec3 normalized_forward = glm::normalize(forward);
      transform.rotation = rotation_from_forward(normalized_forward, up);

      const glm::vec3 right = glm::normalize(glm::cross(normalized_forward, up));
      glm::vec3 movement(0.f);
      if (!want_keyboard) {
        if (input->pressed(Key::W)) {
          movement += normalized_forward;
        }
        if (input->pressed(Key::S)) {
          movement -= normalized_forward;
        }
        if (input->pressed(Key::D)) {
          movement += right;
        }
        if (input->pressed(Key::A)) {
          movement -= right;
        }
        if (input->pressed(Key::E) || input->pressed(Key::Space)) {
          movement += up;
        }
        if (input->pressed(Key::Q) || input->pressed(Key::LeftControl)) {
          movement -= up;
        }
      }

      const bool moving = glm::dot(movement, movement) > 0.000001f;
      const float boost = input->pressed(Key::LeftShift) || input->pressed(Key::RightShift)
        ? free.boost_multiplier
        : 1.f;
      const glm::vec3 target_velocity =
        moving ? glm::normalize(movement) * (free.move_speed * boost) : glm::vec3(0.f);
      const float blend = free.damping > 0.f ? 1.f - std::exp(-free.damping * delta_seconds) : 1.f;
      free.velocity = glm::mix(free.velocity, target_velocity, blend);
      if (glm::dot(free.velocity, free.velocity) < 0.0000001f) {
        free.velocity = glm::vec3(0.f);
      }
      transform.position += free.velocity * delta_seconds;

      if (look || moving || speed_changed || glm::dot(free.velocity, free.velocity) > 0.0000001f) {
        world.mark_changed<Transform>(entity);
      }
    });

    if (lock_requested != cursor_locked_state) {
      cursor_locked_state = lock_requested;
      if (cursor_options) {
        cursor_options->locked = lock_requested;
      }
    }
    return hierro::Ok();
  }
} // namespace

std::string_view FreeCameraPlugin::name() const {
  return "free_camera";
}

std::vector<PluginId> FreeCameraPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<TimePlugin>() };
}

hierro::Status FreeCameraPlugin::build(App& app) {
  auto& types = app.world().ensure_resource<TypeRegistry>();
  types.register_component(
    "FreeCamera",
    TypeRegistry::ComponentOps {
      .has =
        [](const World& world, entt::entity entity) {
          return world.valid(entity) && world.registry().all_of<FreeCamera>(entity);
        },
      .get =
        [](const World& world, entt::entity entity) -> StatusOr<JsonValue> {
          if (!world.valid(entity) || !world.registry().all_of<FreeCamera>(entity)) {
            return NotFound("component 'FreeCamera' is not present on the entity");
          }
          return to_json(extract_free_camera_config(world.registry().get<FreeCamera>(entity)));
        },
      .insert_or_patch =
        [](World& world, entt::entity entity, const JsonValue& patch) -> Status {
          if (!world.valid(entity)) {
            return NotFound("entity is not alive");
          }
          if (!patch.is_object()) {
            return InvalidArgument("FreeCamera patch must be an object");
          }
          auto* existing = world.registry().try_get<FreeCamera>(entity);
          FreeCameraConfigData data =
            existing ? extract_free_camera_config(*existing) : FreeCameraConfigData {};
          HIERRO_RETURN_IF_ERROR(patch_from_json(data, patch));
          if (existing) {
            apply_free_camera_config(*existing, data);
            world.mark_changed<FreeCamera>(entity);
          } else {
            FreeCamera free;
            apply_free_camera_config(free, data);
            world.emplace<FreeCamera>(entity, free);
          }
          return Ok();
        },
      .remove =
        [](World& world, entt::entity entity) {
          if (!world.valid(entity) || !world.registry().all_of<FreeCamera>(entity)) {
            return false;
          }
          world.registry().remove<FreeCamera>(entity);
          return true;
        },
    }
  );
  app.add_system(Stage::Update, [this](World& world) -> hierro::Status {
    return update_free_camera(world, this->cursor_locked_);
  });
  return hierro::Ok();
}

} // namespace hierro
