#include "hierro/scene2d/pan_camera_plugin.hpp"
#include "hierro/core/app.hpp"
#include "hierro/core/input.hpp"
#include "hierro/core/time.hpp"
#include "hierro/scene2d/components_2d.hpp"
#include <algorithm>
#include <cmath>

namespace hierro {

std::string_view PanCameraPlugin::name() const {
  return "pan_camera";
}

std::vector<PluginId> PanCameraPlugin::requires_plugins() const {
  return { plugin_id<InputPlugin>(), plugin_id<TimePlugin>() };
}

hierro::Status PanCameraPlugin::build(App& app) {
  app.world().register_required<Camera2d, Transform>();
  app
    .add_system(
      Stage::Update,
      [](World& world) -> hierro::Status {
        auto* time = world.try_resource<Time>();
        auto* input = world.try_resource<Input>();
        if (!time || !input) {
          return hierro::FailedPrecondition("PanCamera requires Time and Input resources");
        }
        const auto* capture = world.try_resource<UiInputCapture>();
        const bool want_mouse = capture && capture->want_mouse;
        const bool want_keyboard = capture && capture->want_keyboard;
        const float delta_seconds = std::max(time->unscaled_delta_seconds, 0.f);
        const glm::vec2 mouse_delta = input->mouse_delta();
        const glm::vec2 scroll = input->scroll_delta();
        const bool drag = input->pressed(MouseButton::Middle) || input->pressed(MouseButton::Right);

        auto view = world.registry().view<Camera2d, Transform, PanCamera>();
        view.each([&](entt::entity entity, Camera2d& camera, Transform& transform, PanCamera& pan) {
          if (!pan.enabled) {
            return;
          }
          bool changed = false;
          const float min_zoom = std::min(pan.min_zoom, pan.max_zoom);
          const float max_zoom = std::max(pan.min_zoom, pan.max_zoom);
          camera.zoom = std::clamp(camera.zoom, min_zoom, max_zoom);
          const float safe_zoom = std::max(camera.zoom, 0.0001f);

          if (!want_keyboard) {
            const float x = (input->pressed(Key::D) || input->pressed(Key::Right) ? 1.f : 0.f)
              - (input->pressed(Key::A) || input->pressed(Key::Left) ? 1.f : 0.f);
            const float y = (input->pressed(Key::W) || input->pressed(Key::Up) ? 1.f : 0.f)
              - (input->pressed(Key::S) || input->pressed(Key::Down) ? 1.f : 0.f);
            if (std::abs(x) > 0.f || std::abs(y) > 0.f) {
              transform.position.x += x * (pan.pan_speed * delta_seconds / safe_zoom);
              transform.position.y += y * (pan.pan_speed * delta_seconds / safe_zoom);
              changed = true;
            }
          }

          if (pan.drag_pan && !want_mouse && drag) {
            transform.position.x -= mouse_delta.x / safe_zoom;
            transform.position.y += mouse_delta.y / safe_zoom;
            changed = true;
          }

          if (!want_mouse && std::abs(scroll.y) > 0.0001f) {
            camera.zoom *= std::exp(scroll.y * pan.zoom_sensitivity);
            changed = true;
          }
          camera.zoom = std::clamp(camera.zoom, min_zoom, max_zoom);
          if (changed) {
            world.mark_changed<Transform>(entity);
            world.mark_changed<Camera2d>(entity);
          }
        });
        return hierro::Ok();
      }
    )
    .main_thread();
  return hierro::Ok();
}

} // namespace hierro
