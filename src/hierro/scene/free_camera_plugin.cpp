#include "hierro/scene/free_camera_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/scene/components.hpp"
#include <algorithm>
#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace hierro {
namespace {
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
} // namespace

std::string_view FreeCameraPlugin::name() const {
  return "free_camera";
}

std::vector<PluginId> FreeCameraPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<TimePlugin>() };
}

hierro::Status FreeCameraPlugin::build(App& app) {
  app
    .add_system(
      Stage::Update,
      [this](World& world) -> hierro::Status {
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
        view.each(
          [&](entt::entity entity, Transform& transform, const Camera& camera, FreeCamera& free) {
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
              free.move_speed = std::clamp(
                free.move_speed * std::pow(factor, scroll.y),
                min_speed,
                max_speed
              );
              speed_changed = true;
            }

            const glm::vec3 up = safe_up(free.world_up);
            const glm::vec3 reference = yaw_reference(up);
            const glm::vec3 forward0 = glm::normalize(reference - up * glm::dot(reference, up));
            const glm::vec3 right0 = glm::normalize(glm::cross(forward0, up));

            if (!free.initialized) {
              const glm::vec3 initial_forward =
                glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
              free.yaw = std::atan2(
                glm::dot(initial_forward, right0),
                glm::dot(initial_forward, forward0)
              );
              free.pitch =
                std::asin(std::clamp(glm::dot(initial_forward, up), -1.f, 1.f));
              free.initialized = true;
            }

            if (look) {
              const glm::vec2 delta = input->mouse_delta();
              free.yaw += delta.x * free.look_sensitivity;
              free.pitch =
                std::clamp(free.pitch - delta.y * free.look_sensitivity, -1.55f, 1.55f);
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
            const float boost =
              input->pressed(Key::LeftShift) || input->pressed(Key::RightShift)
              ? free.boost_multiplier
              : 1.f;
            const glm::vec3 target_velocity =
              moving ? glm::normalize(movement) * (free.move_speed * boost) : glm::vec3(0.f);
            const float blend = free.damping > 0.f
              ? 1.f - std::exp(-free.damping * delta_seconds)
              : 1.f;
            free.velocity = glm::mix(free.velocity, target_velocity, blend);
            if (glm::dot(free.velocity, free.velocity) < 0.0000001f) {
              free.velocity = glm::vec3(0.f);
            }
            transform.position += free.velocity * delta_seconds;

            if (
              look || moving || speed_changed
              || glm::dot(free.velocity, free.velocity) > 0.0000001f
            ) {
              world.mark_changed<Transform>(entity);
            }
          }
        );

        if (lock_requested != this->cursor_locked_) {
          this->cursor_locked_ = lock_requested;
          if (cursor_options) {
            cursor_options->locked = lock_requested;
          }
        }
        return hierro::Ok();
      }
    )
    .main_thread();
  return hierro::Ok();
}

} // namespace hierro
