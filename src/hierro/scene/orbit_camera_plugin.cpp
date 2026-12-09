#include "hierro/scene/orbit_camera_plugin.hpp"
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

  glm::quat rotation_from_forward(const glm::vec3& forward, const glm::vec3& up) {
    const glm::vec3 right = glm::normalize(glm::cross(forward, up));
    const glm::vec3 corrected_up = glm::normalize(glm::cross(right, forward));
    return glm::quat_cast(glm::mat3(right, corrected_up, -forward));
  }

  glm::vec3 orbit_direction(float yaw, float pitch) {
    const float cos_pitch = std::cos(pitch);
    return glm::vec3(
      cos_pitch * std::sin(yaw),
      std::sin(pitch),
      cos_pitch * std::cos(yaw)
    );
  }
} // namespace

std::string_view OrbitCameraPlugin::name() const {
  return "orbit_camera";
}

std::vector<PluginId> OrbitCameraPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<TimePlugin>() };
}

hierro::Status OrbitCameraPlugin::build(App& app) {
  app
    .add_system(
      Stage::Update,
      [](World& world) -> hierro::Status {
        auto* time = world.try_resource<Time>();
        auto* input = world.try_resource<Input>();
        if (!time || !input) {
          return hierro::FailedPrecondition("OrbitCamera requires Time and Input resources");
        }
        const auto* capture = world.try_resource<UiInputCapture>();
        const bool want_mouse = capture && capture->want_mouse;
        const float delta_seconds = std::max(time->unscaled_delta_seconds, 0.f);
        const glm::vec2 mouse_delta = input->mouse_delta();
        const glm::vec2 scroll = input->scroll_delta();
        const bool shift =
          input->pressed(Key::LeftShift) || input->pressed(Key::RightShift);
        const bool right = input->pressed(MouseButton::Right) && !want_mouse;
        const bool left = input->pressed(MouseButton::Left) && !want_mouse;
        const bool middle = input->pressed(MouseButton::Middle) && !want_mouse;
        const bool pan_drag = middle || (right && shift);

        auto view = world.registry().view<Transform, const Camera, OrbitCamera>();
        view.each(
          [&](entt::entity entity, Transform& transform, const Camera& camera, OrbitCamera& orbit) {
            if (!camera.active || !orbit.enabled) {
              return;
            }

            bool changed = !orbit.initialized;
            if (!orbit.initialized) {
              glm::vec3 offset = transform.position - orbit.focus;
              float length = glm::length(offset);
              if (length < 0.0001f) {
                offset = orbit_direction(orbit.yaw, orbit.pitch) * orbit.distance;
                length = orbit.distance;
              }
              orbit.distance = std::clamp(
                length,
                std::min(orbit.min_distance, orbit.max_distance),
                std::max(orbit.min_distance, orbit.max_distance)
              );
              orbit.yaw = std::atan2(offset.x, offset.z);
              orbit.pitch = std::asin(
                std::clamp(offset.y / std::max(length, 0.0001f), -1.f, 1.f)
              );
              orbit.initialized = true;
            }

            const bool orbit_drag = right && !shift;
            const bool left_orbit = orbit.left_drag_orbit && left && !shift;
            if (orbit_drag || left_orbit) {
              orbit.yaw -= mouse_delta.x * orbit.rotate_sensitivity;
              orbit.pitch = std::clamp(
                orbit.pitch - mouse_delta.y * orbit.rotate_sensitivity,
                orbit.min_pitch,
                orbit.max_pitch
              );
              changed = true;
            }

            if (pan_drag) {
              const glm::vec3 up = safe_up(glm::vec3(0.f, 1.f, 0.f));
              const glm::vec3 to_camera = transform.position - orbit.focus;
              const glm::vec3 forward = glm::dot(to_camera, to_camera) > 0.000001f
                ? -glm::normalize(to_camera)
                : -orbit_direction(orbit.yaw, orbit.pitch);
              glm::vec3 right_axis = glm::cross(forward, up);
              if (glm::dot(right_axis, right_axis) < 0.000001f) {
                right_axis = glm::vec3(1.f, 0.f, 0.f);
              } else {
                right_axis = glm::normalize(right_axis);
              }
              const glm::vec3 up_axis = glm::normalize(glm::cross(right_axis, forward));
              const float scale = orbit.pan_sensitivity * orbit.distance;
              orbit.focus -= right_axis * (mouse_delta.x * scale);
              orbit.focus += up_axis * (mouse_delta.y * scale);
              changed = true;
            }

            if (!want_mouse && std::abs(scroll.y) > 0.0001f) {
              orbit.distance *= std::exp(-scroll.y * orbit.zoom_sensitivity);
              changed = true;
            }
            orbit.distance = std::clamp(
              orbit.distance,
              std::min(orbit.min_distance, orbit.max_distance),
              std::max(orbit.min_distance, orbit.max_distance)
            );
            orbit.pitch = std::clamp(orbit.pitch, orbit.min_pitch, orbit.max_pitch);

            const glm::vec3 target_position =
              orbit.focus + orbit_direction(orbit.yaw, orbit.pitch) * orbit.distance;
            const glm::vec3 previous_position = transform.position;
            const float blend = orbit.damping > 0.f
              ? 1.f - std::exp(-orbit.damping * delta_seconds)
              : 1.f;
            transform.position = glm::mix(transform.position, target_position, blend);

            const glm::vec3 to_focus = orbit.focus - transform.position;
            const glm::vec3 forward = glm::dot(to_focus, to_focus) > 0.000001f
              ? glm::normalize(to_focus)
              : -orbit_direction(orbit.yaw, orbit.pitch);
            transform.rotation = rotation_from_forward(forward, safe_up(glm::vec3(0.f, 1.f, 0.f)));

            const glm::vec3 position_delta = transform.position - previous_position;
            if (changed || glm::dot(position_delta, position_delta) > 0.0000001f) {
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
