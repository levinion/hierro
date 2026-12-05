#include "hierro/scene/fly_camera_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/core/input.hpp"
#include "hierro/scene/components.hpp"
#include "hierro/scene/scene_plugin.hpp"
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

std::string_view FlyCameraPlugin::name() const {
  return "fly_camera";
}

std::vector<PluginId> FlyCameraPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<TimePlugin>() };
}

hierro::Status FlyCameraPlugin::build(App& app) {
  app
    .add_system(
      Stage::Update,
      [this](World& world) -> hierro::Status {
        auto* time = world.try_resource<Time>();
        auto* input = world.try_resource<Input>();
        if (!time || !input) {
          return hierro::FailedPrecondition("FlyCamera requires Time and Input resources");
        }
        auto* capture = world.try_resource<UiInputCapture>();
        auto* cursor_options = world.try_resource<CursorOptions>();
        const bool want_mouse = capture && capture->want_mouse;
        const bool want_keyboard = capture && capture->want_keyboard;
        if (input->just_pressed(Key::Escape) && !want_keyboard) {
          world.send_event(AppExit { 0 });
        }
        const bool look = input->pressed(MouseButton::Right) && !want_mouse;
        if (cursor_options) {
          cursor_options->locked = look;
        }
        this->cursor_locked_ = look;

        auto view = world.registry().view<Transform, const Camera, FlyCamera>();
        view.each(
          [&](entt::entity entity, Transform& transform, const Camera& camera, FlyCamera& fly) {
            if (!camera.active) {
              return;
            }

            const glm::vec3 up = safe_up(fly.world_up);
            const glm::vec3 reference = yaw_reference(up);
            const glm::vec3 forward0 = glm::normalize(reference - up * glm::dot(reference, up));
            const glm::vec3 right0 = glm::normalize(glm::cross(forward0, up));

            if (!fly.initialized) {
              const glm::vec3 initial_forward =
                glm::normalize(transform.rotation * glm::vec3(0.f, 0.f, -1.f));
              fly.yaw =
                std::atan2(glm::dot(initial_forward, right0), glm::dot(initial_forward, forward0));
              fly.pitch = std::asin(std::clamp(glm::dot(initial_forward, up), -1.f, 1.f));
              fly.initialized = true;
            }

            if (look) {
              const glm::vec2 delta = input->mouse_delta();
              fly.yaw += delta.x * fly.look_sensitivity;
              fly.pitch = std::clamp(fly.pitch - delta.y * fly.look_sensitivity, -1.55f, 1.55f);
            }

            const glm::vec3 forward =
              std::cos(fly.pitch) * (std::cos(fly.yaw) * forward0 + std::sin(fly.yaw) * right0)
              + std::sin(fly.pitch) * up;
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
            const bool moved = glm::dot(movement, movement) > 0.000001f;
            if (moved) {
              const float speed =
                fly.move_speed * (input->pressed(Key::LeftShift) ? fly.boost_multiplier : 1.f);
              transform.position += glm::normalize(movement) * speed * time->delta_seconds;
            }
            if (look || moved) {
              world.mark_changed<Transform>(entity);
            }
          }
        );
        return hierro::Ok();
      }
    )
    .main_thread();
  return hierro::Ok();
}
} // namespace hierro
